#include "mach.hpp"

#include "../vm/devices/fw_devs.hpp"

namespace syle {

    namespace {

        constexpr bool page_aligned(uint64_t v) noexcept {
            return (v & (machine::kPageSize - 1u)) == 0;
        }

        constexpr bool range_ok(uint64_t base, uint64_t size) noexcept {
            return size > 0 && base <= UINT64_MAX - (size - 1u);
        }

    }  // namespace

    bool machine::rollback_partial(::vmm::quota &mm, ::vmm::admit &dm, vm &dst) noexcept {
        bool clean = true;
        // Only undo device stubs registered by this failed build; never wipe
        // pre-existing bus routes that did not belong to this build attempt.
        if (_stubs_registered) {
            vm_devices::unregister_firmware_stubs(dst.devs());
            _stubs_registered = false;
        }

        // 1. Revoke passthrough DMA devices first before unmapping Stage-2 or freeing HPA.
        for (unsigned i = 0; i < _pt_count; ++i) {
            if (_pt_active[i]) {
                const size_t before = dm.assigned_count(_vm_id);
                if (dm.try_revoke(_vm_id, _pt_grants[i])) {
                    _pt_active[i] = false;
                    _pt_grants[i] = {};
                } else {
                    clean = false;
                    if (dm.assigned_count(_vm_id) < before) {
                        _pt_active[i] = false;
                        _pt_grants[i] = {};
                    }
                }
            }
        }
        bool any_pt_active = false;
        for (unsigned i = 0; i < _pt_count; ++i) {
            if (_pt_active[i])
                any_pt_active = true;
        }
        if (!any_pt_active)
            _pt_count = 0;
        if (dm.assigned_count(_vm_id) != 0 || dm.has_retained(_vm_id))
            clean = false;

        // 2. Unmap Stage-2 regions only once all DMA devices are cleanly revoked.
        bool mmu_safe = (dm.assigned_count(_vm_id) == 0) && !dm.has_retained(_vm_id);
        if (mmu_safe) {
            if (auto *mem = dst.memory()) {
                if (_fw_mapped) {
                    if (!mem->unmap(_fw_gpa))
                        mmu_safe = false;
                    else
                        _fw_mapped = false;
                }
                if (_high_mapped) {
                    if (!mem->unmap(_high_ram_base))
                        mmu_safe = false;
                    else
                        _high_mapped = false;
                }
                if (_low_mapped) {
                    if (!mem->unmap(0))
                        mmu_safe = false;
                    else
                        _low_mapped = false;
                }
                if (mem->failed())
                    mmu_safe = false;
            } else if (_fw_mapped || _high_mapped || _low_mapped) {
                mmu_safe = false;
            }
        }
        if (!mmu_safe)
            clean = false;

        // 3. Free host physical extents only after Stage-2 unmapping succeeded.
        if (mmu_safe) {
            if (_fw_grant.id != 0 && !mm.try_free(_vm_id, _fw_grant))
                clean = false;
            if (_high_grant.id != 0 && !mm.try_free(_vm_id, _high_grant))
                clean = false;
            if (_low_grant.id != 0 && !mm.try_free(_vm_id, _low_grant))
                clean = false;
            if (mm.active_count(_vm_id) != 0 || mm.has_retained(_vm_id))
                clean = false;
        }

        if (clean) {
            _cfg = {};
            _vm_id = 0;
            _low_ram_sz = 0;
            _high_ram_base = 0;
            _high_ram_sz = 0;
            _fw_gpa = 0;
            _built = false;
            _failed = false;
        } else {
            _failed = true;
        }
        return clean;
    }

    bool machine::build(const mach_cfg &cfg, ::vmm::quota &mm, ::vmm::admit &dm, hv &, vm &dst, uint64_t vm_id) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || _busy || _built || _failed || !vm_id)
            return false;
        if (!cfg.vcpus || cfg.vcpus > SYLE_GUEST_MAX_VCPUS || !cfg.ram_sz || !page_aligned(cfg.ram_sz))
            return false;
        if (!page_aligned(cfg.mmio_base) || !page_aligned(cfg.mmio_sz))
            return false;
        if (cfg.mmio_sz && !range_ok(cfg.mmio_base, cfg.mmio_sz))
            return false;
        if (cfg.fw_sz) {
            if (!cfg.fw_img || !page_aligned(cfg.fw_sz) || cfg.fw_sz > UINT64_C(0x100000000))
                return false;
        }
        if (cfg.pci_pt && cfg.pt_count > 0 && (!cfg.pt_bdfs || cfg.pt_count > kMaxPtGrants))
            return false;

        auto *mem = dst.memory();
        if (!mem || mem->failed())
            return false;
        // Require an exclusive, clean resource pool for vm_id before any side effects
        // so rollback_partial() and try_teardown() only ever affect grants owned by this build.
        if (mm.active_count(vm_id) != 0 || mm.has_retained(vm_id) ||
            dm.assigned_count(vm_id) != 0 || dm.has_retained(vm_id))
            return false;

        uint64_t low_sz = cfg.ram_sz;
        uint64_t high_base = 0;
        uint64_t high_sz = 0;
        if (cfg.mmio_sz && cfg.ram_sz > cfg.mmio_base) {
            low_sz = cfg.mmio_base;
            high_base = cfg.mmio_base + cfg.mmio_sz;
            high_sz = cfg.ram_sz - low_sz;
            if (!range_ok(high_base, high_sz))
                return false;
        }

        uint64_t fw_gpa = 0;
        if (cfg.fw_sz) {
            fw_gpa = UINT64_C(0x100000000) - static_cast<uint64_t>(cfg.fw_sz);
            if (low_sz > fw_gpa)
                return false;
            if (high_sz && high_base < UINT64_C(0x100000000) && high_base + high_sz > fw_gpa)
                return false;
        }

        _busy = true;
        _cfg = cfg;
        _vm_id = vm_id;
        _low_ram_sz = low_sz;
        _high_ram_base = high_base;
        _high_ram_sz = high_sz;
        _fw_gpa = fw_gpa;

        bool ok = true;
        if (low_sz > 0) {
            ok = mm.alloc(vm_id, low_sz, 0, _low_grant) &&
                 mem->map_ram(0, _low_grant.ext, kPermRwx, kMemTypeWb, true);
            if (ok)
                _low_mapped = true;
        }
        if (ok && high_sz > 0) {
            ok = mm.alloc(vm_id, high_sz, 0, _high_grant) &&
                 mem->map_ram(high_base, _high_grant.ext, kPermRwx, kMemTypeWb, true);
            if (ok)
                _high_mapped = true;
        }
        if (ok && cfg.fw_sz > 0) {
            ok = mm.alloc(vm_id, cfg.fw_sz, 0, _fw_grant) &&
                 mem->map_ram(fw_gpa, _fw_grant.ext, kPermRx, kMemTypeWb, false);
            if (ok)
                _fw_mapped = true;
        }
        if (ok && cfg.pci_pt && cfg.pt_count > 0) {
            for (unsigned i = 0; i < cfg.pt_count; ++i) {
                if (!dm.assign(vm_id, cfg.pt_bdfs[i], _pt_grants[_pt_count])) {
                    ok = false;
                    break;
                }
                _pt_active[_pt_count] = true;
                ++_pt_count;
            }
        }
        if (ok) {
            if (!vm_devices::register_firmware_stubs(dst.devs())) {
                ok = false;
            } else {
                _stubs_registered = true;
            }
        }
        if (ok && !mem->pub()) {
            ok = false;
        }

        if (!ok) {
            (void)rollback_partial(mm, dm, dst);
            _busy = false;
            return false;
        }

        _built = true;
        _busy = false;
        return true;
    }

    bool machine::reset(vm &dst) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || _busy || !_built || _failed)
            return false;
        auto *mem = dst.memory();
        if (!mem || mem->failed()) {
            _failed = true;
            return false;
        }
        _busy = true;
        const bool ok = mem->sync();
        _busy = false;
        if (!ok) {
            _failed = true;
            return false;
        }
        return true;
    }

    bool machine::try_teardown(::vmm::quota &mm, ::vmm::admit &dm, vm &dst) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || _busy)
            return false;
        if (!_built && !_failed && !_vm_id)
            return true;
        _busy = true;
        bool clean = true;
        if (_stubs_registered) {
            vm_devices::unregister_firmware_stubs(dst.devs());
            _stubs_registered = false;
        }
        if (_built && !dst.devs().try_close_all())
            clean = false;

        for (unsigned i = 0; i < _pt_count; ++i) {
            if (_pt_active[i]) {
                const size_t before = dm.assigned_count(_vm_id);
                if (dm.try_revoke(_vm_id, _pt_grants[i])) {
                    _pt_active[i] = false;
                    _pt_grants[i] = {};
                } else {
                    clean = false;
                    if (dm.assigned_count(_vm_id) < before) {
                        _pt_active[i] = false;
                        _pt_grants[i] = {};
                    }
                }
            }
        }
        bool any_pt_active = false;
        for (unsigned i = 0; i < _pt_count; ++i) {
            if (_pt_active[i])
                any_pt_active = true;
        }
        if (!any_pt_active)
            _pt_count = 0;
        if (dm.has_retained(_vm_id) && !dm.reap(_vm_id))
            clean = false;

        // Close Stage-2 MMU only once all DMA devices are cleanly revoked.
        bool mmu_closed = (dm.assigned_count(_vm_id) == 0) && !dm.has_retained(_vm_id);
        if (mmu_closed) {
            if (auto *mem = dst.memory()) {
                if (!mem->closed() && !mem->try_close())
                    mmu_closed = false;
                if (mmu_closed) {
                    _low_mapped = false;
                    _high_mapped = false;
                    _fw_mapped = false;
                }
            }
        }
        if (!mmu_closed)
            clean = false;

        if (mmu_closed) {
            if (_fw_grant.id != 0 && !mm.try_free(_vm_id, _fw_grant))
                clean = false;
            if (_high_grant.id != 0 && !mm.try_free(_vm_id, _high_grant))
                clean = false;
            if (_low_grant.id != 0 && !mm.try_free(_vm_id, _low_grant))
                clean = false;
            if (mm.has_retained(_vm_id) && !mm.reap(_vm_id))
                clean = false;
            if (mm.active_count(_vm_id) != 0 || mm.has_retained(_vm_id))
                clean = false;
        }

        if (clean) {
            _cfg = {};
            _vm_id = 0;
            _low_ram_sz = 0;
            _high_ram_base = 0;
            _high_ram_sz = 0;
            _fw_gpa = 0;
            _built = false;
            _failed = false;
        } else {
            _failed = true;
        }
        _busy = false;
        return clean;
    }

}  // namespace syle
