#include "support/busy_scope.hpp"
#include "vmm.hpp"

namespace {
    using syle::memory_binding;

    bool stopped(void *context) {
        auto &b = *static_cast<memory_binding *>(context);
        return b._ops.quiescent(b._ops.context, static_cast<firmware_memory *>(b._platform_ctx));
    }

    bool invalidate(void *context, uint64_t root) {
        auto &b = *static_cast<memory_binding *>(context);
        return b._ops.invalidate(b._ops.context, static_cast<firmware_memory *>(b._platform_ctx), root);
    }

    bool detached(void *context) {
        auto &b = *static_cast<memory_binding *>(context);
        return b._physical.detached();
    }

    bool release_pages(void *context) {
        return static_cast<memory_binding *>(context)->_physical.try_close();
    }

    bool resolve(void *context, uint64_t offset, uint64_t *hpa) {
        const auto &p = *static_cast<memory_binding::pages *>(context);
        if ((offset & 4095) || offset >= p.size)
            return false;
        *hpa = p.tokens[offset / 4096];
        return *hpa != 0;
    }

    unsigned cache_type(void *context, uint64_t offset) {
        const auto &p = *static_cast<memory_binding::pages *>(context);
        return p.platform->leaf_type(p.platform_ctx, p.gpa + offset);
    }

    bool map_bar(void *context, unsigned slot, uint64_t gpa, uint64_t hpa, size_t size, const fwm_mmio_hole *holes,
                 bool large, bool wc) {
        return static_cast<memory_binding *>(context)->map_bar(slot, gpa, hpa, size, holes, large, wc);
    }

    bool unmap_bar(void *context, unsigned slot) {
        return static_cast<memory_binding *>(context)->unmap_bar(slot);
    }

    bool update_types(void *context) {
        auto *logical = static_cast<memory_binding *>(context)->_logical;
        return logical && logical->refresh_types();
    }
}  // namespace

namespace syle {
    bool memory_binding::prepare(const sg_memory_ops &ops, const void *code, size_t code_size, const void *vars,
                                 size_t vars_size, unsigned bits) noexcept {
        if (!can_reset(false))
            return false;
        detail::busy_scope guard(_busy);
        if (!_physical.open(ops, code, code_size, vars, vars_size, bits))
            return false;
        _setup_failed = true;
        if (!_tables.initialize({bits, true, true, true, true}, _platform.table_pages(_platform_ctx),
                                {this, stopped, invalidate, detached, release_pages}))
            return false;

        mach::detail::memory_region_slice plan[max_static_regions]{};
        const size_t count = _platform.build_regions(_platform_ctx, plan, max_static_regions);
        if (!count || count > max_static_regions)
            return false;
        for (size_t i = 0; i < count; ++i) {
            if (!plan[i].size)
                continue;
            _backends[i] = {_platform_ctx, &_platform, plan[i].tokens, plan[i].gpa, plan[i].size};
            if (!_logical->add({plan[i].gpa,
                                plan[i].size,
                                plan[i].kind,
                                plan[i].permissions,
                                6,
                                {backing_kind::pages, 0, &_backends[i], resolve, cache_type}}))
                return false;
        }
        _platform.publish_eptp(_platform_ctx, _tables.eptp());
        _platform.bind_address_space(_platform_ctx, this, ::map_bar, ::unmap_bar, update_types);
        _setup_failed = false;
        return true;
    }

    bool memory_binding::publish() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        detail::busy_scope guard(_busy);
        return _physical.publish() && _logical->publish();
    }

    bool memory_binding::can_enter() const noexcept {
        return _logical && _logical->ready();
    }

    bool memory_binding::synchronize() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        detail::busy_scope guard(_busy);
        return _logical->synchronize();
    }

    bool memory_binding::close() noexcept {
        if (_busy)
            return false;
        detail::busy_scope guard(_busy);
        if ((_logical && !_logical->close_regions()) || !_physical.try_close())
            return false;
        for (auto &n : _bar_counts)
            n = 0;
        _setup_failed = false;
        return true;
    }

    bool memory_binding::retain() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        detail::busy_scope guard(_busy);
        if (!_physical.retain())
            return false;
        _logical->suspend();
        return true;
    }

    bool memory_binding::warm_reset(const uint8_t *code, size_t bytes) noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        detail::busy_scope guard(_busy);
        _logical->suspend();
        return _physical.warm_reset(code, bytes);
    }

    bool memory_binding::unmap_bar(unsigned slot) noexcept {
        if (slot >= max_mmio_bars || _setup_failed || !_logical || !_tables.can_edit())
            return false;
        while (_bar_counts[slot]) {
            const unsigned i = _bar_counts[slot] - 1;
            if (!_logical->remove(_bar_bases[slot][i]))
                return false;
            --_bar_counts[slot];
        }
        _platform.clear_bar(_platform_ctx, slot);
        return true;
    }

    bool memory_binding::map_bar(unsigned slot, uint64_t gpa, uint64_t hpa, size_t size, const fwm_mmio_hole *holes,
                                 bool large, bool wc) noexcept {
        if (slot >= max_mmio_bars || _setup_failed || !_logical || !_tables.can_edit())
            return false;
        uint64_t old_gpa = 0, old_size = 0;
        const bool had_old = _platform.get_bar(_platform_ctx, slot, old_gpa, old_size);
        for (uint64_t offset = 0; offset < size; offset += 4096) {
            const auto *r = _logical->find(gpa + offset);
            if (r && (!had_old || r->gpa < old_gpa || r->gpa + r->size > old_gpa + old_size))
                return false;
        }
        if (!unmap_bar(slot))
            return false;
        auto trapped = [&](uint64_t off) {
            for (unsigned j = 0; holes && j < 2; ++j)
                if (holes[j].size && off < holes[j].offset + holes[j].size && holes[j].offset < off + 4096)
                    return true;
            return false;
        };
        for (uint64_t start = 0; start < size;) {
            bool hole = trapped(start);
            uint64_t end = start + 4096;
            while (end < size && trapped(end) == hole)
                end += 4096;
            auto &count = _bar_counts[slot];
            if (count == 5) {
                _setup_failed = true;
                _logical->suspend();
                return false;
            }
            mem_region region{
                gpa + start, end - start,  region_kind::mmio,
                3,           wc ? 1u : 0u, {hole ? backing_kind::trapped : backing_kind::contiguous, hpa + start},
                large};
            _bar_bases[slot][count++] = region.gpa;
            if (!_logical->add(region)) {
                _setup_failed = true;
                _logical->suspend();
                return false;
            }
            start = end;
        }
        _platform.set_bar(_platform_ctx, slot, gpa, hpa, size, large);
        return true;
    }
}  // namespace syle

namespace {
    int drain_memory(void *context) {
        const auto *binding = static_cast<const syle::memory_binding *>(context);
        return binding && binding->closed() ? 0 : 1;
    }

    constinit const hv_instance_service memory_service{drain_memory};
}  // namespace

namespace syle {
    memory_binding *vmm::find_memory(const firmware_memory *memory) noexcept {
        auto *binding = _memory.get();
        return binding && binding->_physical.owns(memory) ? binding : nullptr;
    }

    bool vmm::bind_memory(firmware_memory *memory, const fwm_cpp_lifecycle_ops *ops) noexcept {
        if (!memory || !ops || !ops->context || !ops->can_release || !ops->can_retain || !ops->quiescent ||
            !ops->invalidate || _manager_closed || _transitioning || _vm._step_tx.is_busy() ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        auto *binding = _memory.get();
        const bool fresh = !binding;
        if (fresh) {
            for (auto &cpu : _vm._cpus)
                if (cpu.get())
                    return false;
            if (!mach::detail::mach_mem::accepts(*memory))
                return false;
            binding = &_memory.construct(*memory, *ops);
            if (!_vm.bind_memory(make_ept_mmu(binding->_tables), ops->context)) {
                _memory.reset();
                return false;
            }
            binding->_logical = _vm.memory();
        }
        if (!binding->_physical.owns(memory) || !binding->_physical.matches(*ops))
            return false;
        const void *provider = nullptr;
        if (!register_service(&memory_service, binding, &provider)) {
            if (fresh) {
                binding->_logical = nullptr;
                if (!_vm.unbind_memory())
                    __builtin_trap();
                _memory.reset();
            }
            return false;
        }
        if (!binding->_physical.bind_provider(provider))
            __builtin_trap();
        return true;
    }
}  // namespace syle
