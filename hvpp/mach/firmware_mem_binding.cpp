#include "firmware_mem_binding.hpp"

#include "../support/busy_scope.hpp"
#include "../vmm.hpp"

namespace {
    using syle::mach::firmware_mem_binding;
    using syle::mach::firmware_mem_slot;

    int drain_firmware_memory(void *context);
    constinit const hv_instance_service firmware_memory_service{drain_firmware_memory};

    uint64_t alloc_table_page(void *context, unsigned level, uint64_t hint) noexcept {
        const auto &tp = static_cast<const firmware_mem_binding *>(context)->_table_pages;
        return tp.allocate ? tp.allocate(tp.context, level, hint) : 0u;
    }

    uint64_t *map_table_page(void *context, uint64_t pa) noexcept {
        const auto &tp = static_cast<const firmware_mem_binding *>(context)->_table_pages;
        return tp.map ? tp.map(tp.context, pa) : nullptr;
    }

    bool owns_table_page(void *context, uint64_t pa) noexcept {
        const auto &tp = static_cast<const firmware_mem_binding *>(context)->_table_pages;
        return tp.owns ? tp.owns(tp.context, pa) : false;
    }

    bool stopped(void *context) noexcept {
        auto &b = *static_cast<firmware_mem_binding *>(context);
        return b._ops.quiescent(b._ops.context, static_cast<firmware_memory *>(b._platform_ctx));
    }

    bool invalidate(void *context, uint64_t root) noexcept {
        auto &b = *static_cast<firmware_mem_binding *>(context);
        return b._ops.invalidate(b._ops.context, static_cast<firmware_memory *>(b._platform_ctx), root);
    }

    bool detached(void *context) noexcept {
        auto &b = *static_cast<firmware_mem_binding *>(context);
        return b._physical.detached();
    }

    bool release_pages(void *context) noexcept {
        return static_cast<firmware_mem_binding *>(context)->_physical.try_close();
    }

    bool resolve(void *context, uint64_t offset, uint64_t *hpa) {
        const auto &p = *static_cast<firmware_mem_binding::pages *>(context);
        if ((offset & 4095) || offset >= p.size)
            return false;
        *hpa = p.tokens[offset / 4096];
        return *hpa != 0;
    }

    unsigned cache_type(void *context, uint64_t offset) {
        const auto &p = *static_cast<firmware_mem_binding::pages *>(context);
        return p.platform->leaf_type(p.platform_ctx, p.gpa + offset);
    }

    bool map_bar(void *context, unsigned slot, uint64_t gpa, uint64_t hpa, size_t size, const fwm_mmio_hole *holes,
                 bool large, bool wc) {
        return static_cast<firmware_mem_binding *>(context)->map_bar(slot, gpa, hpa, size, holes, large, wc);
    }

    bool unmap_bar(void *context, unsigned slot) {
        return static_cast<firmware_mem_binding *>(context)->unmap_bar(slot);
    }

    bool update_types(void *context) {
        auto *logical = static_cast<firmware_mem_binding *>(context)->_logical;
        return logical && logical->refresh_types();
    }
}  // namespace

namespace {
    int drain_firmware_memory(void *context) {
        const auto *slot = static_cast<const firmware_mem_slot *>(context);
        const auto *binding = slot ? slot->get() : nullptr;
        return binding && binding->closed() ? 0 : 1;
    }
}  // namespace

namespace syle::mach {

    int firmware_mem_slot::drain(void *context) {
        return drain_firmware_memory(context);
    }

    void firmware_mem_slot::on_unbind(void *context) noexcept {
        if (auto *slot = static_cast<firmware_mem_slot *>(context))
            if (auto *binding = slot->_slot.get())
                binding->_logical = nullptr;
    }

    void firmware_mem_slot::on_destroy(void *context) noexcept {
        if (auto *slot = static_cast<firmware_mem_slot *>(context)) {
            slot->_bound = false;
            if (auto *binding = slot->_slot.get()) {
                // Invoked strictly after vmm::shutdown() unbinds vmem, draining the sole borrowed view.
                binding->_stage2.revoke_mmu();
                if (binding->_stage2_host) {
                    if (binding->_stage2.release_managed(*binding->_stage2_host) != hv_status::ok)
                        __builtin_trap();
                    binding->_stage2_host = nullptr;
                }
            }
            slot->_slot.reset();
        }
    }

    bool firmware_mem_slot::bind(vmm &root, firmware_memory *memory,
                                 const fwm_cpp_lifecycle_ops *ops) noexcept {
        if (!memory || !ops || !ops->context || !ops->can_release || !ops->can_retain || !ops->quiescent ||
            !ops->invalidate)
            return false;
        auto *binding = _slot.get();
        const bool fresh = !binding;
        if (!root.can_bind_memory(fresh))
            return false;
        const void *provider = nullptr;
        if (fresh) {
            if (_bound || !detail::mach_mem::accepts(*memory))
                return false;
            binding = &_slot.construct(*memory, *ops);
            if (binding->_stage2.acquire_managed(root.arch()) != hv_status::ok) {
                _slot.reset();
                return false;
            }
            binding->_stage2_host = &root.arch();
            hv::mmu mmu{};
            if (binding->_stage2.borrow_mmu(mmu) != hv_status::ok) {
                if (binding->_stage2.release_managed(root.arch()) != hv_status::ok)
                    __builtin_trap();
                binding->_stage2_host = nullptr;
                _slot.reset();
                return false;
            }
            auto *logical = root.attach_memory(
                mmu, ops->context, &firmware_memory_service,
                {&firmware_memory_service, this, &firmware_mem_slot::on_unbind, &firmware_mem_slot::on_destroy,
                 &binding->_stage2},
                &provider);
            if (!logical) {
                binding->_stage2.revoke_mmu();
                if (binding->_stage2.release_managed(root.arch()) != hv_status::ok)
                    __builtin_trap();
                binding->_stage2_host = nullptr;
                _slot.reset();
                return false;
            }
            _bound = true;
            binding->_logical = logical;
        } else {
            if (!_bound || root.memory_owner(&firmware_memory_service) != this || !binding->_physical.owns(memory) ||
                !binding->_physical.matches(*ops))
                return false;
            if (!root.rebind_memory_service(&firmware_memory_service, &firmware_memory_service, this, &provider))
                return false;
        }
        if (!binding->_physical.bind_provider(provider))
            __builtin_trap();
        return true;
    }

    firmware_mem_binding *find_firmware_memory(const vmm &root, const firmware_memory *memory) noexcept {
        auto *slot = static_cast<firmware_mem_slot *>(root.memory_owner(&firmware_memory_service));
        return slot ? slot->find(memory) : nullptr;
    }

    bool firmware_mem_binding::prepare(const sg_memory_ops &ops, const void *code, size_t code_size, const void *vars,
                                       size_t vars_size, unsigned bits) noexcept {
        if (!can_reset(false))
            return false;
        syle::detail::busy_scope guard(_busy);
        if (!_physical.open(ops, code, code_size, vars, vars_size, bits))
            return false;
        _setup_failed = true;
        _table_pages = _platform.table_pages(_platform_ctx);
        const stage2_table_ops table_ops{this, alloc_table_page, map_table_page, owns_table_page};
        const stage2_control_ops ctrl_ops{this, stopped, invalidate, detached, release_pages};
        uint64_t eptp = 0;
        if (_stage2.init_managed(bits, table_ops, ctrl_ops, eptp) != hv_status::ok)
            return false;

        detail::memory_region_slice plan[max_static_regions]{};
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
        _platform.publish_eptp(_platform_ctx, eptp);
        _platform.bind_address_space(_platform_ctx, this, ::map_bar, ::unmap_bar, update_types);
        _setup_failed = false;
        return true;
    }

    bool firmware_mem_binding::publish() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        syle::detail::busy_scope guard(_busy);
        return _physical.publish() && _logical->publish();
    }

    bool firmware_mem_binding::can_enter() const noexcept {
        return _logical && _logical->ready();
    }

    bool firmware_mem_binding::synchronize() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        syle::detail::busy_scope guard(_busy);
        return _logical->synchronize();
    }

    bool firmware_mem_binding::close() noexcept {
        if (_busy)
            return false;
        syle::detail::busy_scope guard(_busy);
        if ((_logical && !_logical->close_regions()) || !_physical.try_close())
            return false;
        for (auto &n : _bar_counts)
            n = 0;
        _setup_failed = false;
        return true;
    }

    bool firmware_mem_binding::retain() noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        syle::detail::busy_scope guard(_busy);
        if (!_physical.retain())
            return false;
        _logical->suspend();
        return true;
    }

    bool firmware_mem_binding::warm_reset(const uint8_t *code, size_t bytes) noexcept {
        if (_busy || _setup_failed || !_logical || _logical->failed())
            return false;
        syle::detail::busy_scope guard(_busy);
        _logical->suspend();
        return _physical.warm_reset(code, bytes);
    }

    abi::hv_mmu_rc firmware_mem_binding::translate(uint64_t gpa, abi::hv_mmu_map &out) const noexcept {
        return _stage2.translate(gpa, out);
    }

    bool firmware_mem_binding::unmap_bar(unsigned slot) noexcept {
        if (slot >= max_mmio_bars || _setup_failed || !_logical || !_stage2.can_edit())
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

    bool firmware_mem_binding::map_bar(unsigned slot, uint64_t gpa, uint64_t hpa, size_t size,
                                       const fwm_mmio_hole *holes, bool large, bool wc) noexcept {
        if (slot >= max_mmio_bars || _setup_failed || !_logical || !_stage2.can_edit())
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

}  // namespace syle::mach
