#include "assemble.hpp"

#include "../vm/devices/fw_devs.hpp"

namespace vmm {

    namespace {

        constexpr bool page_aligned(uint64_t v) noexcept {
            return (v & (vm_assembly::kPageSize - 1u)) == 0;
        }

        constexpr bool range_ok(uint64_t base, uint64_t size) noexcept {
            return size > 0 && base <= UINT64_MAX - (size - 1u);
        }

    }  // namespace

    bool vm_assembly::has_resources() const noexcept {
        if (_vm_id != 0 || _low_mapped || _high_mapped || _fw_mapped || _stubs_registered || _pt_count != 0 ||
            _low_grant.id != 0 || _high_grant.id != 0 || _fw_grant.id != 0)
            return true;
        for (unsigned i = 0; i < kMaxPtGrants; ++i) {
            if (_pt_active[i])
                return true;
        }
        return false;
    }

    bool vm_assembly::has_pending_partial() const noexcept {
        return _vm_id != 0 && !_stubs_registered;
    }

    void vm_assembly::clear_receipt() noexcept {
        _vm_id = 0;
        _low_ram_sz = 0;
        _high_ram_base = 0;
        _high_ram_sz = 0;
        _fw_gpa = 0;
        _low_grant = {};
        _high_grant = {};
        _fw_grant = {};
        for (unsigned i = 0; i < kMaxPtGrants; ++i) {
            _pt_grants[i] = {};
            _pt_active[i] = false;
        }
        _pt_count = 0;
        _low_mapped = false;
        _high_mapped = false;
        _fw_mapped = false;
        _stubs_registered = false;
    }

    bool vm_assembly::rollback_partial(quota &mm, admit &dm, syle::vm &dst) noexcept {
        bool clean = true;
        // 仅撤销本次失败装配注册的固件桩，不破坏原有总线路由。
        if (_stubs_registered) {
            syle::vm_devices::unregister_firmware_stubs(dst.devs());
            _stubs_registered = false;
        }

        // 1. DMA-before-release：先吊销所有直通 DMA 设备，再解除 Stage-2 映射与释放物理页。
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

        // 2. 仅在全部直通设备彻底吊销后解除本次映射的 Stage-2 区域。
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

        // 3. 仅在 Stage-2 解除映射成功后释放宿主机物理内存授予。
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

        if (clean)
            clear_receipt();
        return clean;
    }

    bool vm_assembly::assemble(const assembly_cfg &cfg, quota &mm, admit &dm, syle::hv &, syle::vm &dst,
                               uint64_t vm_id) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || has_resources() || !vm_id)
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
            if (!syle::vm_devices::register_firmware_stubs(dst.devs())) {
                ok = false;
            } else {
                _stubs_registered = true;
            }
        }
        if (ok && !mem->pub())
            ok = false;

        if (!ok) {
            (void)rollback_partial(mm, dm, dst);
            return false;
        }
        return true;
    }

    bool vm_assembly::sync_reset(syle::vm &dst) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || !assembled())
            return false;
        auto *mem = dst.memory();
        if (!mem || mem->failed())
            return false;
        return mem->sync();
    }

    bool vm_assembly::try_teardown(quota &mm, admit &dm, syle::vm &dst) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit)
            return false;
        if (!has_resources())
            return true;

        bool clean = true;
        const bool was_assembled = assembled();
        if (_stubs_registered) {
            syle::vm_devices::unregister_firmware_stubs(dst.devs());
            _stubs_registered = false;
        }
        if (was_assembled && !dst.devs().try_close_all())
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

        // 仅在全部直通 DMA 设备吊销完成后关闭 Stage-2 MMU。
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

        if (clean)
            clear_receipt();
        return clean;
    }

}  // namespace vmm
