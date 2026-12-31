#include "assembly.hpp"
#include "mgr.hpp"

namespace vmm {

    namespace {

        void clear_receipt(assembly_receipt &r) noexcept {
            r.vm_id = 0;
            r.low_ram_sz = 0;
            r.high_ram_base = 0;
            r.high_ram_sz = 0;
            r.fw_gpa = 0;
            r.fw_sz = 0;
            r.vars_gpa = 0;
            r.vars_sz = 0;
            r.low_grant = {};
            r.high_grant = {};
            r.fw_grant = {};
            r.vars_grant = {};
            for (unsigned i = 0; i < assembly_receipt::kMaxPtGrants; ++i) {
                r.pt_grants[i] = {};
                r.pt_active[i] = false;
            }
            r.pt_count = 0;
            r.low_authorized = false;
            r.high_authorized = false;
            r.fw_authorized = false;
            r.vars_authorized = false;
            r.low_mapped = false;
            r.high_mapped = false;
            r.fw_mapped = false;
            r.vars_mapped = false;
            r.firmware = {};
            r.close_devs_on_teardown = false;
        }

        bool rollback_partial(quota &mm, admit &dm, syle::vm &dst, assembly_receipt &r) noexcept {
            bool clean = true;
            // 仅撤销本次失败装配注册的板级固件，不触碰调用前已存在的总线路由。
            if (r.firmware.active() && !syle::pc_board::unregister_firmware(dst.devs(), r.firmware))
                clean = false;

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

            // 2. 仅在全部 DMA 设备吊销完成后解除 Stage-2 映射；首次 unmap 失败即停止继续分段 unmap。
            bool mmu_safe = (dm.assigned_count(r.vm_id) == 0) && !dm.has_retained(r.vm_id);
            if (mmu_safe) {
                if (auto *mem = dst.memory()) {
                    bool unmap_failed = mem->failed();
                    auto unmap_segment = [&](uint64_t gpa, bool &mapped) noexcept {
                        if (!unmap_failed && mapped) {
                            if (mem->unmap(gpa))
                                mapped = false;
                            else
                                unmap_failed = true;
                        }
                    };
                    unmap_segment(r.vars_gpa, r.vars_mapped);
                    unmap_segment(r.fw_gpa, r.fw_mapped);
                    unmap_segment(r.high_ram_base, r.high_mapped);
                    unmap_segment(0u, r.low_mapped);
                    if (unmap_failed || mem->failed())
                        mmu_safe = false;
                } else if (r.vars_mapped || r.fw_mapped || r.high_mapped || r.low_mapped) {
                    mmu_safe = false;
                }
            }
            if (!mmu_safe)
                clean = false;

            // 3. 仅在 Stage-2 解除映射完成后按 revoke_window -> try_free 顺序释放物理内存授权。
            if (mmu_safe) {
                auto rollback_segment = [&](mem_grant &grant, uint64_t gpa, bool &authorized) noexcept {
                    if (authorized) {
                        if (mm.revoke_window(r.vm_id, grant, gpa))
                            authorized = false;
                        else
                            clean = false;
                    }
                    if (!authorized && grant.id != 0 && !mm.try_free(r.vm_id, grant))
                        clean = false;
                };
                rollback_segment(r.vars_grant, r.vars_gpa, r.vars_authorized);
                rollback_segment(r.fw_grant, r.fw_gpa, r.fw_authorized);
                rollback_segment(r.high_grant, r.high_ram_base, r.high_authorized);
                rollback_segment(r.low_grant, 0u, r.low_authorized);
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
        if (cfg.fw_sz && (!cfg.fw_img || !cfg.phys_write))
            return false;
        if (cfg.vars_sz && (!cfg.fw_sz || !cfg.vars_img || !cfg.phys_write))
            return false;
        if (cfg.pci_pt && cfg.pt_count > 0 && (!cfg.pt_bdfs || cfg.pt_count > kMaxPtGrants))
            return false;

        syle::pc_mem_layout layout{};
        const syle::pc_board_spec spec{cfg.ram_sz, cfg.mmio_base, cfg.mmio_sz, cfg.fw_sz, cfg.vars_sz};
        if (!syle::pc_board::compute_layout(spec, layout))
            return false;

        auto *mem = dst.memory();
        if (!mem || mem->failed())
            return false;
        // 要求 vm_id 资源池完全干净，确保失败回滚与拆卸只影响本次装配拥有的授权。
        if (mm.active_count(vm_id) != 0 || mm.has_retained(vm_id) ||
            dm.assigned_count(vm_id) != 0 || dm.has_retained(vm_id))
            return false;

        receipt.vm_id = vm_id;
        receipt.low_ram_sz = layout.low_ram_sz;
        receipt.high_ram_base = layout.high_ram_base;
        receipt.high_ram_sz = layout.high_ram_sz;
        receipt.fw_gpa = layout.fw_gpa;
        receipt.fw_sz = layout.fw_sz;
        receipt.vars_gpa = layout.vars_gpa;
        receipt.vars_sz = layout.vars_sz;

        auto map_segment = [&](uint64_t gpa, uint64_t size, uint8_t perm, bool large, const void *img, size_t img_sz,
                               mem_grant &grant, bool &authorized, bool &mapped) noexcept -> bool {
            if (!mm.alloc(vm_id, size, 0, grant))
                return false;
            if (img_sz > 0 &&
                !syle::pc_board::load_image(grant.ext, img, img_sz, cfg.phys_write, cfg.phys_write_ctx))
                return false;
            if (!mm.authorize(vm_id, grant, gpa, perm, kMemTypeWb))
                return false;
            authorized = true;
            if (!mem->map_ram(gpa, grant.ext, perm, kMemTypeWb, large))
                return false;
            mapped = true;
            return true;
        };

        bool ok = true;
        if (layout.low_ram_sz > 0) {
            ok = map_segment(layout.low_ram_base, layout.low_ram_sz, kPermRwx, true, nullptr, 0, receipt.low_grant,
                             receipt.low_authorized, receipt.low_mapped);
        }
        if (ok && layout.high_ram_sz > 0) {
            ok = map_segment(layout.high_ram_base, layout.high_ram_sz, kPermRwx, true, nullptr, 0, receipt.high_grant,
                             receipt.high_authorized, receipt.high_mapped);
        }
        if (ok && layout.fw_sz > 0) {
            ok = map_segment(layout.fw_gpa, layout.fw_sz, kPermRx, false, cfg.fw_img, cfg.fw_sz, receipt.fw_grant,
                             receipt.fw_authorized, receipt.fw_mapped);
        }
        if (ok && layout.vars_sz > 0) {
            ok = map_segment(layout.vars_gpa, layout.vars_sz, kPermRwx, false, cfg.vars_img, cfg.vars_sz,
                             receipt.vars_grant, receipt.vars_authorized, receipt.vars_mapped);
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
        if (ok && !syle::pc_board::register_firmware(dst.devs(), layout.fw_gpa, layout.fw_sz, receipt.firmware))
            ok = false;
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

    bool vm_assembly::try_close_vm(admit &dm, syle::vm &dst, assembly_receipt &receipt) noexcept {
        auto edit = dst.acquire_aperture_edit();
        if (!edit)
            return false;
        if (receipt.empty())
            return true;

        bool clean = true;
        bool fw_cleared = true;
        if (receipt.firmware.active() && !syle::pc_board::unregister_firmware(dst.devs(), receipt.firmware)) {
            fw_cleared = false;
            clean = false;
        }

        if (fw_cleared && receipt.close_devs_on_teardown) {
            if (dst.devs().try_close_all())
                receipt.close_devs_on_teardown = false;
            else
                clean = false;
        }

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

        // 独立内存清理（AGENTS.md §3）：非持有虚拟总线/固件失败不阻断 Guest RAM vmem 解映射与关闭；
        // 仅直通 DMA 未完全吊销并回收时阻断 Stage-2 解映射与关闭（DMA-before-release）。
        const bool dma_clear = receipt.dma_cleared() &&
                               (dm.assigned_count(receipt.vm_id) == 0) && !dm.has_retained(receipt.vm_id);
        bool mmu_closed = dma_clear;
        if (mmu_closed) {
            if (auto *mem = dst.memory()) {
                bool unmap_failed = mem->failed();
                auto unmap_segment = [&](uint64_t gpa, bool &mapped) noexcept {
                    if (!unmap_failed && mapped) {
                        if (mem->unmap(gpa))
                            mapped = false;
                        else
                            unmap_failed = true;
                    }
                };
                unmap_segment(receipt.vars_gpa, receipt.vars_mapped);
                unmap_segment(receipt.fw_gpa, receipt.fw_mapped);
                unmap_segment(receipt.high_ram_base, receipt.high_mapped);
                unmap_segment(0u, receipt.low_mapped);
                if (unmap_failed) {
                    if (mem->try_close()) {
                        receipt.vars_mapped = false;
                        receipt.fw_mapped = false;
                        receipt.high_mapped = false;
                        receipt.low_mapped = false;
                    } else {
                        mmu_closed = false;
                    }
                } else if (!mem->closed() && !mem->try_close()) {
                    mmu_closed = false;
                }
            } else if (!receipt.mem_unmapped()) {
                mmu_closed = false;
            }
        }
        if (!mmu_closed)
            clean = false;

        return clean;
    }

    bool vm_assembly::try_release_quota(quota &mm, assembly_receipt &receipt) noexcept {
        if (receipt.empty())
            return true;
        // Fail-closed：直通 DMA 未清零或 Stage-2 映射未全部解除前禁止返还配额；
        // 非持有虚拟总线/固件关闭失败不阻断独立配额返还，但阻断最终 clear_receipt。
        if (!receipt.dma_cleared() || !receipt.mem_unmapped())
            return false;

        bool clean = true;
        auto release_segment = [&](mem_grant &grant, uint64_t gpa, bool &authorized) noexcept {
            if (authorized && grant.id != 0) {
                if (mm.revoke_window(receipt.vm_id, grant, gpa))
                    authorized = false;
            }
            if (grant.id != 0) {
                if (mm.try_free(receipt.vm_id, grant)) {
                    authorized = false;
                } else {
                    if (grant.id == 0)
                        authorized = false;
                    clean = false;
                }
            } else if (authorized) {
                authorized = false;
            }
        };
        release_segment(receipt.vars_grant, receipt.vars_gpa, receipt.vars_authorized);
        release_segment(receipt.fw_grant, receipt.fw_gpa, receipt.fw_authorized);
        release_segment(receipt.high_grant, receipt.high_ram_base, receipt.high_authorized);
        release_segment(receipt.low_grant, 0u, receipt.low_authorized);
        if (mm.has_retained(receipt.vm_id) && !mm.reap(receipt.vm_id))
            clean = false;
        if (mm.active_count(receipt.vm_id) != 0 || mm.has_retained(receipt.vm_id))
            clean = false;

        if (clean && receipt.devs_closed())
            clear_receipt(receipt);
        return clean;
    }

    bool vm_assembly::try_teardown(quota &mm, admit &dm, syle::vm &dst, assembly_receipt &receipt) noexcept {
        const bool vm_ok = try_close_vm(dm, dst, receipt);
        if (receipt.empty())
            return vm_ok;
        const bool mem_ready = receipt.dma_cleared() && receipt.mem_unmapped() &&
                               dm.assigned_count(receipt.vm_id) == 0 && !dm.has_retained(receipt.vm_id) &&
                               (!dst.memory() || dst.memory()->closed());
        const bool quota_ok = mem_ready && try_release_quota(mm, receipt);
        return vm_ok && quota_ok;
    }

    bool mgr::slot::assemble(const assembly_cfg &cfg, assembly_receipt &receipt) noexcept {
        if (!_owner || _manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
            return false;
        return vm_assembly::assemble(cfg, _owner->_quota, _owner->_admit, _vm, _vm_id, receipt);
    }

    bool mgr::slot::try_close_vm(assembly_receipt &receipt) noexcept {
        if (!_owner || _manager_closed)
            return false;
        const bool allowed_phase =
            (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED ||
             _phase == HV_INSTANCE_DRAINING);
        if (!allowed_phase || (_transitioning && _phase != HV_INSTANCE_DRAINING))
            return false;
        return vm_assembly::try_close_vm(_owner->_admit, _vm, receipt);
    }

    bool mgr::slot::try_release_quota(assembly_receipt &receipt) noexcept {
        if (!_owner || _manager_closed)
            return false;
        const bool allowed_phase =
            (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED ||
             _phase == HV_INSTANCE_DRAINING);
        if (!allowed_phase || (_transitioning && _phase != HV_INSTANCE_DRAINING))
            return false;
        if (_owner->_admit.assigned_count(_vm_id) != 0 || _owner->_admit.has_retained(_vm_id))
            return false;
        if (auto *mem = _vm.memory(); mem && !mem->closed())
            return false;
        return vm_assembly::try_release_quota(_owner->_quota, receipt);
    }

    bool mgr::slot::try_teardown(assembly_receipt &receipt) noexcept {
        if (!_owner || _manager_closed)
            return false;
        const bool allowed_phase =
            (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED ||
             _phase == HV_INSTANCE_DRAINING);
        if (!allowed_phase || (_transitioning && _phase != HV_INSTANCE_DRAINING))
            return false;
        return vm_assembly::try_teardown(_owner->_quota, _owner->_admit, _vm, receipt);
    }

}  // namespace vmm
