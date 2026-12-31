#include "assembly.hpp"

#include "../vm/devices/fw_devs.hpp"

namespace vmm {

    namespace {

        constexpr bool page_aligned(uint64_t v) noexcept {
            return (v & (vm_assembly::kPageSize - 1u)) == 0;
        }

        constexpr bool range_ok(uint64_t base, uint64_t size) noexcept {
            return size > 0 && base <= UINT64_MAX - (size - 1u);
        }

        void clear_receipt(assembly_receipt &r) noexcept {
            r.vm_id = 0;
            r.low_ram_sz = 0;
            r.high_ram_base = 0;
            r.high_ram_sz = 0;
            r.fw_gpa = 0;
            r.low_grant = {};
            r.high_grant = {};
            r.fw_grant = {};
            for (unsigned i = 0; i < assembly_receipt::kMaxPtGrants; ++i) {
                r.pt_grants[i] = {};
                r.pt_active[i] = false;
            }
            r.pt_count = 0;
            r.low_mapped = false;
            r.high_mapped = false;
            r.fw_mapped = false;
            r.stubs_registered = false;
            r.close_devs_on_teardown = false;
        }

        bool rollback_partial(quota &mm, admit &dm, syle::vm &dst, assembly_receipt &r) noexcept {
            bool clean = true;
            // 仅撤销本次失败装配注册的固件桩，不触碰调用前已存在的总线路由。
            if (r.stubs_registered) {
                syle::vm_devices::unregister_firmware_stubs(dst.devs());
                r.stubs_registered = false;
            }

            // 1. DMA-before-release：优先吊销全部直通设备。
            for (unsigned i = 0; i < r.pt_count; ++i) {
                if (r.pt_active[i]) {
                    const size_t before = dm.assigned_count(r.vm_id);
                    if (dm.try_revoke(r.vm_id, r.pt_grants[i])) {
                        r.pt_active[i] = false;
                        r.pt_grants[i] = {};
                    } else {
                        clean = false;
                        if (dm.assigned_count(r.vm_id) < before) {
                            r.pt_active[i] = false;
                            r.pt_grants[i] = {};
                        }
                    }
                }
            }
            bool any_pt_active = false;
            for (unsigned i = 0; i < r.pt_count; ++i) {
                if (r.pt_active[i])
                    any_pt_active = true;
            }
            if (!any_pt_active)
                r.pt_count = 0;
            if (dm.assigned_count(r.vm_id) != 0 || dm.has_retained(r.vm_id))
                clean = false;

            // 2. 仅在全部 DMA 设备吊销完成后解除 Stage-2 映射。
            bool mmu_safe = (dm.assigned_count(r.vm_id) == 0) && !dm.has_retained(r.vm_id);
            if (mmu_safe) {
                if (auto *mem = dst.memory()) {
                    if (r.fw_mapped) {
                        if (!mem->unmap(r.fw_gpa))
                            mmu_safe = false;
                        else
                            r.fw_mapped = false;
                    }
                    if (r.high_mapped) {
                        if (!mem->unmap(r.high_ram_base))
                            mmu_safe = false;
                        else
                            r.high_mapped = false;
                    }
                    if (r.low_mapped) {
                        if (!mem->unmap(0))
                            mmu_safe = false;
                        else
                            r.low_mapped = false;
                    }
                    if (mem->failed())
                        mmu_safe = false;
                } else if (r.fw_mapped || r.high_mapped || r.low_mapped) {
                    mmu_safe = false;
                }
            }
            if (!mmu_safe)
                clean = false;

            // 3. 仅在 Stage-2 解除映射完成后释放物理内存授权。
            if (mmu_safe) {
                if (r.fw_grant.id != 0 && !mm.try_free(r.vm_id, r.fw_grant))
                    clean = false;
                if (r.high_grant.id != 0 && !mm.try_free(r.vm_id, r.high_grant))
                    clean = false;
                if (r.low_grant.id != 0 && !mm.try_free(r.vm_id, r.low_grant))
                    clean = false;
                if (mm.active_count(r.vm_id) != 0 || mm.has_retained(r.vm_id))
                    clean = false;
            }

            if (clean)
                clear_receipt(r);
            return clean;
        }

    }  // namespace

    bool vm_assembly::assemble(const assembly_cfg &cfg, quota &mm, admit &dm, syle::vm &dst,
                               uint64_t vm_id, assembly_receipt &receipt) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit || !receipt.empty() || !vm_id)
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
        // 要求 vm_id 资源池完全干净，确保失败回滚与拆卸只影响本次装配拥有的授权。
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

        receipt.vm_id = vm_id;
        receipt.low_ram_sz = low_sz;
        receipt.high_ram_base = high_base;
        receipt.high_ram_sz = high_sz;
        receipt.fw_gpa = fw_gpa;

        bool ok = true;
        if (low_sz > 0) {
            ok = mm.alloc(vm_id, low_sz, 0, receipt.low_grant) &&
                 mem->map_ram(0, receipt.low_grant.ext, kPermRwx, kMemTypeWb, true);
            if (ok)
                receipt.low_mapped = true;
        }
        if (ok && high_sz > 0) {
            ok = mm.alloc(vm_id, high_sz, 0, receipt.high_grant) &&
                 mem->map_ram(high_base, receipt.high_grant.ext, kPermRwx, kMemTypeWb, true);
            if (ok)
                receipt.high_mapped = true;
        }
        if (ok && cfg.fw_sz > 0) {
            ok = mm.alloc(vm_id, cfg.fw_sz, 0, receipt.fw_grant) &&
                 mem->map_ram(fw_gpa, receipt.fw_grant.ext, kPermRx, kMemTypeWb, false);
            if (ok)
                receipt.fw_mapped = true;
        }
        if (ok && cfg.pci_pt && cfg.pt_count > 0) {
            for (unsigned i = 0; i < cfg.pt_count; ++i) {
                if (!dm.assign(vm_id, cfg.pt_bdfs[i], receipt.pt_grants[receipt.pt_count])) {
                    ok = false;
                    break;
                }
                receipt.pt_active[receipt.pt_count] = true;
                ++receipt.pt_count;
            }
        }
        if (ok) {
            if (!syle::vm_devices::register_firmware_stubs(dst.devs()))
                ok = false;
            else
                receipt.stubs_registered = true;
        }
        if (ok && !mem->pub())
            ok = false;

        if (!ok) {
            (void)rollback_partial(mm, dm, dst, receipt);
            return false;
        }

        receipt.close_devs_on_teardown = true;
        return true;
    }

    bool vm_assembly::reset(syle::vm &dst) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit)
            return false;
        auto *mem = dst.memory();
        if (!mem || mem->failed())
            return false;
        return mem->sync();
    }

    bool vm_assembly::try_teardown(quota &mm, admit &dm, syle::vm &dst, assembly_receipt &receipt) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit)
            return false;
        if (receipt.empty())
            return true;

        bool clean = true;
        if (receipt.stubs_registered) {
            syle::vm_devices::unregister_firmware_stubs(dst.devs());
            receipt.stubs_registered = false;
        }
        if (receipt.close_devs_on_teardown && !dst.devs().try_close_all())
            clean = false;

        for (unsigned i = 0; i < receipt.pt_count; ++i) {
            if (receipt.pt_active[i]) {
                const size_t before = dm.assigned_count(receipt.vm_id);
                if (dm.try_revoke(receipt.vm_id, receipt.pt_grants[i])) {
                    receipt.pt_active[i] = false;
                    receipt.pt_grants[i] = {};
                } else {
                    clean = false;
                    if (dm.assigned_count(receipt.vm_id) < before) {
                        receipt.pt_active[i] = false;
                        receipt.pt_grants[i] = {};
                    }
                }
            }
        }
        bool any_pt_active = false;
        for (unsigned i = 0; i < receipt.pt_count; ++i) {
            if (receipt.pt_active[i])
                any_pt_active = true;
        }
        if (!any_pt_active)
            receipt.pt_count = 0;
        if (dm.has_retained(receipt.vm_id) && !dm.reap(receipt.vm_id))
            clean = false;

        // 仅在全部 DMA 设备吊销并回收后关闭 Stage-2 MMU。
        bool mmu_closed = (dm.assigned_count(receipt.vm_id) == 0) && !dm.has_retained(receipt.vm_id);
        if (mmu_closed) {
            if (auto *mem = dst.memory()) {
                if (!mem->closed() && !mem->try_close())
                    mmu_closed = false;
                if (mmu_closed) {
                    receipt.low_mapped = false;
                    receipt.high_mapped = false;
                    receipt.fw_mapped = false;
                }
            }
        }
        if (!mmu_closed)
            clean = false;

        if (mmu_closed) {
            if (receipt.fw_grant.id != 0 && !mm.try_free(receipt.vm_id, receipt.fw_grant))
                clean = false;
            if (receipt.high_grant.id != 0 && !mm.try_free(receipt.vm_id, receipt.high_grant))
                clean = false;
            if (receipt.low_grant.id != 0 && !mm.try_free(receipt.vm_id, receipt.low_grant))
                clean = false;
            if (mm.has_retained(receipt.vm_id) && !mm.reap(receipt.vm_id))
                clean = false;
            if (mm.active_count(receipt.vm_id) != 0 || mm.has_retained(receipt.vm_id))
                clean = false;
        }

        if (clean)
            clear_receipt(receipt);
        return clean;
    }

}  // namespace vmm
