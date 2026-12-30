#include "hw/locking.hpp"
#include "nested/nested_ept.h"
#include "nested/nested_vmx.h"
#include "vp_internal.hpp"
#include <new>

namespace syle::vmx {

    struct vp::nested_ctx::l2_ept02_slot {
            nested_ept_sparse tree{};
            uint64_t eptp12{};
            bool held{};
            uint32_t core{};
            vp *cpu{};

            // Derived leaves cache the source HPA and permissions across turns.
            // Keep this root's edit gate pinned through INVEPT and page-release
            // retries. The global slot array must remain trivially destructible.
            alignas(ept::read_view) std::byte source_storage[sizeof(ept::read_view)]{};
            ept::read_view *source{};

            bool pin_source(const ept::run_permit &turn) noexcept {
                if (source) return true;
                auto *view = ::new (source_storage) ept::read_view{};
                if (!view->acquire(turn)) {
                    view->~read_view();
                    return false;
                }
                source = view;
                return true;
            }

            // The sparse tree returns detached pages through a void callback.
            // Failed frees retain their own retry link in the detached page.
            struct retained_page {
                uint64_t hpa;
                retained_page *next;
            };
            retained_page *retained{};
            nested_sparse_page rejected{};
            bool reject_pending{};

            bool pending() const noexcept { return retained || reject_pending; }

            bool close(const page_allocator_ops &pages) noexcept {
                if (reject_pending && pages.try_free_page(pages.ctx, rejected.hpa, rejected.view)) {
                    rejected = {};
                    reject_pending = false;
                }
                auto **link = &retained;
                while (*link) {
                    auto *page = *link;
                    auto *next = page->next;
                    if (pages.try_free_page(pages.ctx, page->hpa, page))
                        *link = next;
                    else
                        link = &page->next;
                }
                if (!nested_ept_sparse_destroy(&tree) || pending()) return false;
                if (source) {
                    source->~read_view();
                    source = nullptr;
                }
                return true;
            }
    };

    bool vp::l2_ept_page_alloc(void *ctx, nested_sparse_page *page) noexcept {
        auto *slot = static_cast<nested_ctx::l2_ept02_slot *>(ctx);
        auto *cpu = slot->cpu;
        if (!cpu || !page || !cpu->pages.alloc_page || (!cpu->pages.free_page && !cpu->pages.try_free_page))
            return false;
        if (slot->pending())
            return false;
        uint64_t hpa = 0u;
        void *va = nullptr;
        if (!cpu->pages.alloc_page(cpu->pages.ctx, hpa, va))
            return false;
        if (!hpa || !va || (hpa & 4095u) || (reinterpret_cast<uintptr_t>(va) & 4095u)) {
            if (cpu->pages.try_free_page) {
                if (!cpu->pages.try_free_page(cpu->pages.ctx, hpa, va)) {
                    slot->rejected.hpa = hpa;
                    slot->rejected.view = va;
                    slot->reject_pending = true;
                }
            } else {
                cpu->pages.free_page(cpu->pages.ctx, hpa, va);
            }
            return false;
        }
        page->hpa = hpa;
        page->view = va;
        return true;
    }

    void vp::l2_ept_page_free(void *ctx, nested_sparse_page page) noexcept {
        auto *slot = static_cast<nested_ctx::l2_ept02_slot *>(ctx);
        auto *cpu = slot->cpu;
        if (!cpu || page.hpa == 0u)
            return;
        if (cpu->pages.try_free_page) {
            if (cpu->pages.try_free_page(cpu->pages.ctx, page.hpa, page.view))
                return;
            slot->retained = ::new (page.view) nested_ctx::l2_ept02_slot::retained_page{page.hpa, slot->retained};
        } else if (cpu->pages.free_page) {
            cpu->pages.free_page(cpu->pages.ctx, page.hpa, page.view);
        }
    }

    bool vp::l2_ept_flush(void *ctx, uint64_t eptp) noexcept {
        auto *e02 = static_cast<nested_ctx::l2_ept02_slot *>(ctx);
        auto *cpu = e02->cpu;
        if (!cpu)
            return false;
        // A remote VMCLEAR returns to the coordinator before EPT02 teardown.
        // Executing the owner's local instruction there would flush the wrong CPU.
        const auto core = e02->core;
        if (cpu->smp.current_pcpu ? cpu->smp.current_pcpu(cpu->smp.ctx) == core : !cpu->smp.call_on_pcpu) {
            auto *slot = session::registered(static_cast<int32_t>(core));
            if (slot && slot->transport.session && slot->transport.session->cpu.active &&
                slot->transport.session->ops.invept) {
                return slot->transport.session->ops.invept(slot->transport.session->ops.context, eptp);
            }
        }
        if (cpu->smp.broadcast_invept)
            return cpu->smp.broadcast_invept(cpu->smp.ctx, 0u, eptp);
        return false;
    }

    struct vp::nested_ctx::l2_sync_staging {
            hv_nested_l2_ctx ctx{};
            hv_gprs captured_gprs{};
            hv_sregs captured_sregs{};
            uint32_t captured_activity{};
            uint32_t captured_interruptibility{};
            const vp::nested_ctx *captured_owner{};
            uint64_t captured_vmcs02{};
            bool has_captured{};
    };

    constinit vp::nested_ctx::l2_sync_staging vp::nested_ctx::_sync[kHvMaxPcpus]{};

    // Match the logical VMCS12 pool. Two VPs time-sharing a core can both
    // retain a live tree, even when their L1 EPTP values are identical.
    constinit vp::nested_ctx::l2_ept02_slot vp::nested_ctx::_ept02_pool[domain::kMaxCpus]{};

    vp::nested_ctx::l2_ept02_slot *vp::nested_ctx::ept02() noexcept {
        static_assert(domain::kMaxCpus <= UINT8_MAX);
        return _ept02_id ? &_ept02_pool[_ept02_id - 1u] : nullptr;
    }

    void vp::nested_ctx::release_ept02() noexcept {
        auto *slot = ept02();
        slot->tree = {};
        slot->eptp12 = 0;
        slot->cpu = nullptr;
        _ept02_id = 0;
        __atomic_store_n(&slot->held, false, __ATOMIC_RELEASE);
    }

    bool vp::destroy_ept02() noexcept {
        auto *slot = _nested.ept02();
        if (!slot) return true;
        if (!slot->close(pages)) return false;
        _nested.release_ept02();
        return true;
    }

    bool vp::ensure_ept02(uint64_t eptp12) noexcept {
        auto &cpu = *this;
        if (cpu.pcpu_id < 0 || static_cast<size_t>(cpu.pcpu_id) >= backend::kMaxPcpus)
            return false;
        if (auto *existing = _nested.ept02()) {
            auto &s = *existing;
            if (s.core != static_cast<uint32_t>(cpu.pcpu_id)) return false;
            if (s.tree.root && !s.pending() && !s.tree.poisoned && s.eptp12 == eptp12)
                return true;
            if (!s.close(pages))
                return false;
            s.eptp12 = 0;
        } else {
            for (auto &slot : nested_ctx::_ept02_pool) {
                bool empty = false;
                if (!__atomic_compare_exchange_n(&slot.held, &empty, true, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                    continue;
                slot.cpu = &cpu;
                slot.core = static_cast<uint32_t>(cpu.pcpu_id);
                _nested._ept02_id = static_cast<uint8_t>(&slot - nested_ctx::_ept02_pool + 1);
                break;
            }
            if (!_nested._ept02_id) return false;
        }
        auto &s = *_nested.ept02();
        nested_sparse_ops ops{vp::l2_ept_page_alloc, vp::l2_ept_page_free, vp::l2_ept_flush};
        // Preserve L1's IPAT choice on WB RAM. No UC/MMIO mapping may be
        // admitted by this refill path, even when the address is resolvable.
        const auto wb_ram = [](void *, const nested_ept_result *leaf) noexcept {
            return leaf->walk_type == 6 && leaf->leaf_type == 6;
        };
        if (!nested_ept_sparse_init(&s.tree, &ops, &s, 48u) ||
            !nested_ept_sparse_set_typed_admission_pat(&s.tree, wb_ram, nullptr)) {
            if (!s.pending() && s.close(pages))
                _nested.release_ept02();
            return false;
        }
        s.eptp12 = eptp12;
        return true;
    }

    bool vp::sync_l2_call(void *raw) noexcept {
        auto *cpu = static_cast<vp *>(raw);
        if (!cpu || !cpu->remote_call.sess)
            return false;
        auto *sess = cpu->remote_call.sess;
        const uint64_t l2_pa = cpu->remote_call.vmcs_pa;
        if (!sess->cpu.active || !l2_pa || !session::can_stage_vmcs(*sess) ||
            cpu->remote_call.pcpu_id >= backend::kMaxPcpus)
            return false;
        auto &owner = cpu->_nested;
        auto &l2s = owner._sync[cpu->remote_call.pcpu_id];
        const auto &ctx = l2s.ctx;
        auto *slot = session::registered(static_cast<int32_t>(cpu->remote_call.pcpu_id));
        const uint64_t prev_pa = slot ? slot->selected_vmcs_for_sync() : 0u;
        if (l2_pa != owner._cleared_pa) {
            if (!session::clear_vmcs(slot, *sess, l2_pa))
                return false;
            owner._cleared_pa = l2_pa;
            owner._launched = false;
        }
        if (prev_pa != 0u && prev_pa != l2_pa) {
            if (!slot->switch_vmcs(prev_pa, l2_pa))
                return false;
        } else {
            if (!session::select_vmcs(slot, *sess, l2_pa))
                return false;
        }
        // A stale selection could be a different domain's VMCS01. Never stage
        // even a single VMCS02 field until the transport confirms the PA.
        if (slot && slot->transport.current_vmcs && slot->selected_vmcs_for_sync() != l2_pa) {
            cpu->remote_call.vmcs_active_on_fail = true;
            return false;
        }
        // Every path after loading VMCS02 must restore the previous selection.
        // A failed restore leaves the original VMCS02 pinned for owner-core clear.
        const auto finish = [&](bool ok) noexcept {
            l2s.has_captured = false;
            const uint64_t restore_pa = prev_pa ? prev_pa : (!cpu->vmcs_cleared ? cpu->vmcs_pa : 0u);
            if (restore_pa && restore_pa != l2_pa) {
                const bool restored = prev_pa && slot && slot->can_switch_vmcs()
                                          ? slot->switch_vmcs(l2_pa, restore_pa)
                                          : session::select_vmcs(slot, *sess, restore_pa);
                if (!restored || (slot && slot->transport.current_vmcs && slot->selected_vmcs_for_sync() != restore_pa)) {
                    cpu->remote_call.vmcs_active_on_fail = true;
                    return false;
                }
            }
            return ok;
        };

        const auto &ops = sess->ops;
        uint32_t pin_desired = ctx.has_controls ? ctx.pin_controls : 0u;
        if (ctx.has_preempt_timer)
            pin_desired |= (UINT32_C(1) << 6);
        const uint32_t pin_ctls =
            vmcs_codec::adjust_vmx_control(ops, kMsrVmxPinbasedCtls, kMsrVmxTruePinbasedCtls, pin_desired);
        uint32_t exit_desired = (UINT32_C(1) << 9) | (UINT32_C(1) << 15) | (UINT32_C(1) << 18) | (UINT32_C(1) << 19) |
                                (UINT32_C(1) << 20) | (UINT32_C(1) << 21);
        if (ctx.has_controls)
            exit_desired |= ctx.exit_controls;
        const uint32_t exit_ctls =
            vmcs_codec::adjust_vmx_control(ops, kMsrVmxExitCtls, kMsrVmxTrueExitCtls, exit_desired);
        uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
        if (ctx.has_controls)
            entry_desired |= (ctx.entry_controls & ~(UINT32_C(1) << 9));
        if ((ctx.sregs.efer & (UINT64_C(1) << 10)) != 0u)
            entry_desired |= (UINT32_C(1) << 9);
        const uint32_t entry_ctls =
            vmcs_codec::adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
        const bool l1_ept =
            ctx.has_controls && (ctx.proc_controls2 & (1u << 1)) != 0u && ctx.has_eptp && ctx.eptp != 0u;
        uint64_t eptp = cpu->eptp;
        auto *existing_e02 = owner.ept02();
        const bool need_detach =
            (!l1_ept && existing_e02 != nullptr) ||
            (l1_ept && existing_e02 != nullptr && (existing_e02->tree.poisoned || existing_e02->pending() ||
                                                  existing_e02->eptp12 != ctx.eptp));
        if (need_detach && !vmcs_codec::vmcs_write(ops, kVmcsEptp, cpu->eptp))
            return finish(false);
        if (l1_ept) {
            if (!cpu->ensure_ept02(ctx.eptp))
                return finish(false);
            auto *e02 = owner.ept02();
            if (!e02)
                return finish(false);
            eptp = e02->tree.eptp;
        } else if (!cpu->destroy_ept02()) {
            return finish(false);
        }
        const uint64_t cr0_shadow =
            (ctx.cr0_read_shadow != 0u || ctx.cr0_mask != 0u) ? ctx.cr0_read_shadow : ctx.sregs.cr0;
        const uint64_t cr4_shadow =
            (ctx.cr4_read_shadow != 0u || ctx.cr4_mask != 0u) ? ctx.cr4_read_shadow : ctx.sregs.cr4;

        bool ok = vmcs_codec::write_host_state_to_vmcs(ops, sess->host) &&
                  vmcs_codec::vmcs_write(ops, kVmcsLinkPtr, UINT64_MAX) &&
                  vmcs_codec::vmcs_write(ops, kVmcsPinControls, pin_ctls) &&
                  vmcs_codec::vmcs_write(ops, kVmcsExceptionBitmap, ctx.exception_bitmap) &&
                  vmcs_codec::vmcs_write(ops, kVmcsExitControls, exit_ctls) &&
                  vmcs_codec::vmcs_write(ops, kVmcsEntryControls, entry_ctls) &&
                  vmcs_codec::vmcs_write(ops, kVmcsGuestActivityState, ctx.activity_state) &&
                  vmcs_codec::vmcs_write(ops, kVmcsGuestInterruptibility, ctx.interruptibility) &&
                  vmcs_codec::vmcs_write(ops, kVmcsCr0Mask, ctx.cr0_mask) &&
                  vmcs_codec::vmcs_write(ops, kVmcsCr4Mask, ctx.cr4_mask) &&
                  vmcs_codec::vmcs_write(ops, kVmcsCr0ReadShadow, cr0_shadow) &&
                  vmcs_codec::vmcs_write(ops, kVmcsCr4ReadShadow, cr4_shadow) &&
                  vmcs_codec::vmcs_write(ops, kVmcsEptp, eptp) &&
                  (!ctx.has_preempt_timer || vmcs_codec::vmcs_write(ops, kVmcsGuestPreemptTimer, ctx.preempt_timer)) &&
                  vmcs_codec::vmcs_write(ops, kVmcsGuestPat, cpu->msr_pat) &&
                  vmcs_codec::write_regs_to_vmcs(ops, ctx.gprs) && vmcs_codec::write_sregs_to_vmcs(ops, ctx.sregs) &&
                  (*cpu).write_controls_to_vmcs(ops, cpu->controls, false, false) && (*cpu).write_msr_swap_to_vmcs(ops);
        if (ok && ctx.has_controls) {
            uint64_t cur_pri = 0u, cur_sec = 0u;
            ok = slot && slot->read_vmcs(kVmcsPrimaryControls, cur_pri) &&
                 slot->read_vmcs(kVmcsSecondaryControls, cur_sec);
            if (ok) {
                const uint32_t merged_pri =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls, kMsrVmxTrueProcbasedCtls,
                                                   static_cast<uint32_t>(cur_pri) | ctx.proc_controls);
                ok = vmcs_codec::vmcs_write(ops, kVmcsPrimaryControls, merged_pri);
            }
            if (ok) {
                const uint32_t merged_sec =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls2, kMsrVmxProcbasedCtls2,
                                                   static_cast<uint32_t>(cur_sec) | ctx.proc_controls2);
                ok = vmcs_codec::vmcs_write(ops, kVmcsSecondaryControls, merged_sec);
            }
        }
        if (ok) {
            if (ctx.has_entry_intr && (ctx.entry_intr_info & (UINT32_C(1) << 31)) != 0u) {
                ok = vmcs_codec::vmcs_write(ops, kVmcsEntryIntrInfo, 0u) &&
                     vmcs_codec::vmcs_write(ops, kVmcsEntryErrCode, ctx.entry_err_code) &&
                     vmcs_codec::vmcs_write(ops, kVmcsEntryInsnLen, ctx.entry_insn_len) &&
                     vmcs_codec::vmcs_write(ops, kVmcsEntryIntrInfo, ctx.entry_intr_info);
            } else {
                ok = vmcs_codec::vmcs_write(ops, kVmcsEntryIntrInfo, 0u);
            }
        }
        return finish(ok);
    }

    bool vp::refill_ept02(const ept::run_permit &turn, uint64_t qual, uint64_t guest_phys) noexcept {
        if (auto *e02 = _nested.ept02()) {
            ept::read_view view;
            if (view.acquire(turn)) {
                uint8_t access = static_cast<uint8_t>(qual & 7u);
                if (access == 0u)
                    access = 1u;
                const uint64_t page_gpa = guest_phys & ~UINT64_C(4095);
                // Walk the hardware format, including its ignored software bits.
                // A write to guest paging structures can report read + write.
                bool extended{}, timer{};
                (void)_nested.runtime_profile(extended, timer);
                const nested_ept_policy policy{48u, extended, extended};
                const uint8_t requested = access & 2u ? 2u : (access & 4u ? 4u : 1u);
                const auto wres = nested_ept_walk_memory_classified(e02->eptp12, page_gpa, requested,
                                                                     ept::read_view::resolve, &view, &policy);
                if (wres.status == NESTED_EPT_OK) {
                    if ((wres.effective02 & access) != access || !e02->pin_source(turn))
                        return false;
                    const auto fres = nested_ept_sparse_fill(&e02->tree, page_gpa, &wres);
                    // Publication includes its own checked INVEPT. An existing
                    // leaf did not repair this fault and cannot justify re-entry.
                    return fres == NESTED_SPARSE_OK;
                }
            }
        }
        return false;
    }

    void vp::nested_ctx::invalidate_capture(uint32_t pcpu_id) noexcept {
        _sync[pcpu_id].has_captured = false;
    }

    void vp::capture_exit(const session &core, bool vmentry_failed) noexcept {
        const auto &cpu = *this;
        if (cpu.pcpu_id < 0 || static_cast<size_t>(cpu.pcpu_id) >= kHvMaxPcpus)
            return;
        auto &l2s = _nested._sync[static_cast<size_t>(cpu.pcpu_id)];
        if (vmentry_failed) {
            l2s.has_captured = false;
            return;
        }
        l2s.captured_gprs = cpu.gprs;
        vmcs_codec::sync_gprs_from_native(l2s.captured_gprs, cpu.native_gpr);
        l2s.captured_sregs = l2s.ctx.sregs;
        uint64_t v = 0u;
        bool cap_ok = true;
        auto rd_u64 = [&](uint32_t fld, uint64_t &dst) noexcept {
            if (!core.read_vmcs(fld, v)) {
                cap_ok = false;
                return;
            }
            dst = v;
        };
        rd_u64(kVmcsGuestRip, l2s.captured_gprs.rip);
        rd_u64(kVmcsGuestRsp, l2s.captured_gprs.rsp);
        rd_u64(kVmcsGuestRflags, l2s.captured_gprs.rflags);
        rd_u64(kVmcsGuestCr0, l2s.captured_sregs.cr0);
        rd_u64(kVmcsGuestCr3, l2s.captured_sregs.cr3);
        rd_u64(kVmcsGuestCr4, l2s.captured_sregs.cr4);
        rd_u64(kVmcsGuestEfer, l2s.captured_sregs.efer);
        rd_u64(kVmcsGuestDr7, l2s.captured_sregs.dr7);
        rd_u64(kVmcsGuestGdtrBase, l2s.captured_sregs.gdt_base);
        if (core.read_vmcs(kVmcsGuestGdtrLimit, v))
            l2s.captured_sregs.gdt_limit = static_cast<uint16_t>(v);
        else
            cap_ok = false;
        rd_u64(kVmcsGuestIdtrBase, l2s.captured_sregs.idt_base);
        if (core.read_vmcs(kVmcsGuestIdtrLimit, v))
            l2s.captured_sregs.idt_limit = static_cast<uint16_t>(v);
        else
            cap_ok = false;
        if (core.read_vmcs(kVmcsGuestSysenterCs, v))
            l2s.captured_sregs.sysenter_cs = static_cast<uint32_t>(v);
        else
            cap_ok = false;
        rd_u64(kVmcsGuestSysenterEsp, l2s.captured_sregs.sysenter_esp);
        rd_u64(kVmcsGuestSysenterEip, l2s.captured_sregs.sysenter_eip);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit,
                                                 kVmcsGuestEsAr, l2s.captured_sregs.es, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit,
                                                 kVmcsGuestCsAr, l2s.captured_sregs.cs, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit,
                                                 kVmcsGuestSsAr, l2s.captured_sregs.ss, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit,
                                                 kVmcsGuestDsAr, l2s.captured_sregs.ds, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit,
                                                 kVmcsGuestFsAr, l2s.captured_sregs.fs, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit,
                                                 kVmcsGuestGsAr, l2s.captured_sregs.gs, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit,
                                                 kVmcsGuestLdtrAr, l2s.captured_sregs.ldtr, true);
        cap_ok &= vmcs_codec::read_seg_from_vmcs(core, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit,
                                                 kVmcsGuestTrAr, l2s.captured_sregs.tr, true);
        if (core.read_vmcs(kVmcsGuestActivityState, v))
            l2s.captured_activity = static_cast<uint32_t>(v);
        else
            cap_ok = false;
        if (core.read_vmcs(kVmcsGuestInterruptibility, v))
            l2s.captured_interruptibility = static_cast<uint32_t>(v);
        else
            cap_ok = false;
        l2s.captured_owner = &_nested;
        l2s.captured_vmcs02 = _nested._exec_pa;
        l2s.has_captured = cap_ok;
    }

    hv_status vp::sync_l2_ctx(uint64_t l2_exec_vmcs_pa, const hv_nested_l2_ctx &ctx) noexcept {
        auto &cpu = *this;
        if (cpu.running || _nested._active)
            return hv_status::busy;
        if (!(cpu).check_unconfirmed_retired())
            return hv_status::hw_fault;
        if (cpu.pcpu_id < 0)
            return hv_status::not_bound;
        if (l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 || l2_exec_vmcs_pa == cpu.vmcs_pa)
            return hv_status::invalid_arg;
        auto *slot = session::registered(cpu.pcpu_id);
        if (!slot || !slot->transport.session)
            return hv_status::unsupported;
        auto &sess = *slot->transport.session;
        if (!sess.cpu.active || sess.quarantined || _nested._active_pcpu >= 0 ||
            (_nested._hardware_pa && _nested._hardware_pa != l2_exec_vmcs_pa) ||
            (_nested._cleared_pa && _nested._cleared_pa != l2_exec_vmcs_pa))
            return hv_status::invalid_state;
        _nested._sync[static_cast<size_t>(cpu.pcpu_id)].ctx = ctx;
        cpu.remote_call = {};
        cpu.remote_call.sess = &sess;
        cpu.remote_call.vmcs_pa = l2_exec_vmcs_pa;
        cpu.remote_call.pcpu_id = static_cast<uint32_t>(cpu.pcpu_id);
        const auto st = (cpu).run_on_pcpu(static_cast<uint32_t>(cpu.pcpu_id), &sync_l2_call, &cpu);
        _nested._sync_failed = st != hv_status::ok;
        // Only the submitter publishes ownership. A timed-out worker may still
        // mutate its staging and restore result until its exact token retires.
        if (st == hv_status::ok || st == hv_status::hw_fault)
            _nested._hardware_pa = l2_exec_vmcs_pa;
        if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail) {
            _nested._active_pcpu = cpu.pcpu_id;
            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
            sess.quarantined = true;
        }
        return st;
    }

    hv_status vp::get_l2(hv_gprs &out_gprs, hv_sregs &out_sregs, uint32_t *out_act,
                           uint32_t *out_intr) const noexcept {
        const auto &cpu = *this;
        if (cpu.pcpu_id < 0 || static_cast<size_t>(cpu.pcpu_id) >= kHvMaxPcpus)
            return hv_status::not_bound;
        const auto &l2s = _nested._sync[static_cast<size_t>(cpu.pcpu_id)];
        if (!l2s.has_captured || !_nested._active || l2s.captured_owner != &_nested ||
            l2s.captured_vmcs02 != _nested._exec_pa)
            return hv_status::invalid_state;
        out_gprs = l2s.captured_gprs;
        out_sregs = l2s.captured_sregs;
        if (out_act)
            *out_act = l2s.captured_activity;
        if (out_intr)
            *out_intr = l2s.captured_interruptibility;
        return hv_status::ok;
    }

    bool vp::restore_l1_host_state_from_vmcs12(const void *vmcs,
                                                 bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                                                 hv_gprs &regs) noexcept {
        auto &cpu = *this;
        hv_sregs host_sr{};
        if (cpu.get_sregs(host_sr) != hv_status::ok)
            return false;
        uint64_t exit_ctls = 0u;
        (void)peek(vmcs, 0x400cu, exit_ctls);
        {
            uint64_t val = 0u;
            const bool host_64 = (exit_ctls & (UINT64_C(1) << 9)) != 0u;
            if (peek(vmcs, 0x6c00u, val) && val != 0u)
                host_sr.cr0 = val;
            if (peek(vmcs, 0x6c02u, val) && val != 0u)
                host_sr.cr3 = val;
            if (peek(vmcs, 0x6c04u, val) && val != 0u)
                host_sr.cr4 = val;
            if ((exit_ctls & (UINT64_C(1) << 21)) && peek(vmcs, 0x2c02u, val))
                host_sr.efer = val;
            else if (host_64)
                host_sr.efer |= UINT64_C(0x500);
            else
                host_sr.efer &= ~UINT64_C(0x500);
            auto load_host_seg = [&](hv_seg &seg, uint32_t sel_field, uint32_t attr_val, bool zero_base) {
                if (peek(vmcs, sel_field, val)) {
                    seg.selector = static_cast<uint16_t>(val);
                    if (zero_base)
                        seg.base = 0u;
                    // VM exit synthesizes a byte-granularity busy TSS. Applying
                    // the flat data limit to it makes the next VMCS01 entry fail.
                    seg.limit = sel_field == 0x0c0cu ? 0x67u : 0xffffffffu;
                    seg.attr = (seg.selector != 0u || sel_field == 0x0c04u) ? attr_val : 0x10000u;
                }
            };
            load_host_seg(host_sr.es, 0x0c00u, 0xc093u, true);
            load_host_seg(host_sr.cs, 0x0c02u, host_64 ? 0xa09bu : 0xc09bu, true);
            load_host_seg(host_sr.ss, 0x0c04u, 0xc093u, true);
            load_host_seg(host_sr.ds, 0x0c06u, 0xc093u, true);
            load_host_seg(host_sr.fs, 0x0c08u, 0xc093u, false);
            load_host_seg(host_sr.gs, 0x0c0au, 0xc093u, false);
            load_host_seg(host_sr.tr, 0x0c0cu, 0x008bu, false);
            host_sr.ldtr = {};
            host_sr.ldtr.attr = 0x10000u;
            host_sr.gdt_limit = host_sr.idt_limit = 0xffffu;
            host_sr.dr7 = 0x400u;
            if (peek(vmcs, 0x6c06u, val))
                host_sr.fs.base = val;
            if (peek(vmcs, 0x6c08u, val))
                host_sr.gs.base = val;
            if (peek(vmcs, 0x6c0au, val))
                host_sr.tr.base = val;
            if (peek(vmcs, 0x6c0cu, val))
                host_sr.gdt_base = val;
            if (peek(vmcs, 0x6c0eu, val))
                host_sr.idt_base = val;
            if (cpu.set_sregs(host_sr) != hv_status::ok)
                return false;
        }
        uint64_t msr_val = 0u;
        if ((exit_ctls & (UINT64_C(1) << 19)) && peek(vmcs, 0x2c00u, msr_val) &&
            cpu.set_msr(kMsrPat, msr_val) != hv_status::ok)
            return false;
        if (peek(vmcs, 0x4c00u, msr_val) && cpu.set_msr(0x174u, msr_val) != hv_status::ok)
            return false;
        if (peek(vmcs, 0x6c10u, msr_val) && cpu.set_msr(0x175u, msr_val) != hv_status::ok)
            return false;
        if (peek(vmcs, 0x6c12u, msr_val) && cpu.set_msr(0x176u, msr_val) != hv_status::ok)
            return false;
        uint64_t host_rip = 0u, host_rsp = 0u;
        if (peek(vmcs, 0x6c16u, host_rip) && host_rip != 0u)
            regs.rip = host_rip;
        if (peek(vmcs, 0x6c14u, host_rsp) && host_rsp != 0u)
            regs.rsp = host_rsp;
        regs.rflags = UINT64_C(0x2);
        return true;
    }

    hv_status vp::reflect_l2(const hv_exit &ex, void *state,
                               bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                               bool (*store)(void *, uint32_t, uint64_t) noexcept,
                               uint64_t (*current)(const void *) noexcept, bool (*returned)(void *) noexcept) noexcept {
        auto &cpu = *this;
        if (cpu.running || !_nested._active || !cpu.on_bound_core() || (!state || (_nested._l1 && state != this)) ||
            !peek || !store || !current || !returned)
            return hv_status::invalid_state;
        // Refuse to write a different selected VMCS12 than the active
        // VMCS02's parent identity. No stale slot or cross-CPU state.
        if (current(state) != _nested._parent_l1_gpa) {
            (void)drain_l2();
            return hv_status::invalid_state;
        }
        if ((ex.raw_reason & UINT32_C(0x80000000)) != 0u) {
            if (drain_l2() != hv_status::ok)
                return hv_status::hw_fault;
            hv_gprs regs{};
            if (cpu.get_regs(regs) != hv_status::ok || !(cpu).restore_l1_host_state_from_vmcs12(state, peek, regs) ||
                cpu.set_regs(regs) != hv_status::ok)
                return hv_status::hw_fault;
            return hv_status::ok;
        }
        hv_gprs l2_gprs{};
        hv_sregs l2_sregs{};
        uint32_t l2_act = 0u, l2_intr = 0u;
        if (get_l2(l2_gprs, l2_sregs, &l2_act, &l2_intr) != hv_status::ok) {
            (void)drain_l2();
            return hv_status::hw_fault;
        }
        const uint32_t basic_reason = ex.raw_reason & 0xffffu;
        const bool need_gpa = (basic_reason == 48u || basic_reason == 49u);
        const bool need_gla = (basic_reason == 48u && (ex.qual & (UINT64_C(1) << 7)) != 0u) ||
                              (basic_reason == 30u && (ex.qual & 16u) != 0u);
        const bool need_insn_info = ((basic_reason >= 18u && basic_reason <= 27u) || basic_reason == 50u ||
                                     basic_reason == 53u || (basic_reason == 30u && (ex.qual & 16u) != 0u));
        const bool need_intr_err =
            (ex.exit_intr_info & (UINT32_C(1) << 31)) != 0u && (ex.exit_intr_info & (UINT32_C(1) << 11)) != 0u;
        const bool need_idt_err =
            (ex.idt_vec_info & (UINT32_C(1) << 31)) != 0u && (ex.idt_vec_info & (UINT32_C(1) << 11)) != 0u;
        constexpr uint32_t kReqExitFields =
            kHvExitValidQual | kHvExitValidInsnLen | kHvExitValidIntrInfo | kHvExitValidIdtVecInfo;
        if ((ex.valid_fields & kReqExitFields) != kReqExitFields ||
            (need_gpa && (ex.valid_fields & kHvExitValidGuestPhys) == 0u) ||
            (need_gla && (ex.valid_fields & kHvExitValidGuestLinear) == 0u) ||
            (need_insn_info && (ex.valid_fields & kHvExitValidInsnInfo) == 0u) ||
            (need_intr_err && (ex.valid_fields & kHvExitValidIntrErr) == 0u) ||
            (need_idt_err && (ex.valid_fields & kHvExitValidIdtVecErr) == 0u)) {
            (void)drain_l2();
            return hv_status::hw_fault;
        }
        bool saved = true;
        auto save = [&](uint32_t field, uint64_t value) noexcept {
            saved = saved && store(state, field, value);
        };
        save(0x4402u, ex.raw_reason);
        save(0x4404u, ex.exit_intr_info);
        save(0x4406u, (ex.valid_fields & kHvExitValidIntrErr) != 0u ? ex.exit_intr_err : 0u);
        save(0x4408u, ex.idt_vec_info);
        save(0x440au, (ex.valid_fields & kHvExitValidIdtVecErr) != 0u ? ex.idt_vec_err : 0u);
        save(0x6400u, ex.qual);
        save(0x440cu, ex.insn_len);
        save(0x440eu, (ex.valid_fields & kHvExitValidInsnInfo) != 0u ? ex.insn_info : 0u);
        save(0x640au, (ex.valid_fields & kHvExitValidGuestLinear) != 0u ? ex.guest_linear : 0u);
        save(0x2400u, (ex.valid_fields & kHvExitValidGuestPhys) != 0u ? ex.guest_phys : 0u);
        {
            save(0x681eu, l2_gprs.rip);
            save(0x681cu, l2_gprs.rsp);
            save(0x6820u, l2_gprs.rflags);
            save(0x6800u, l2_sregs.cr0);
            save(0x6802u, l2_sregs.cr3);
            save(0x6804u, l2_sregs.cr4);
            save(0x2806u, l2_sregs.efer);
            save(0x681au, l2_sregs.dr7);
            save(0x6816u, l2_sregs.gdt_base);
            save(0x4810u, l2_sregs.gdt_limit);
            save(0x6818u, l2_sregs.idt_base);
            save(0x4812u, l2_sregs.idt_limit);
            save(0x4826u, l2_act);
            save(0x4824u, l2_intr);
            save(0x482au, l2_sregs.sysenter_cs);
            save(0x6824u, l2_sregs.sysenter_esp);
            save(0x6826u, l2_sregs.sysenter_eip);
            auto store_seg = [&](const hv_seg &seg, uint32_t sel, uint32_t lim, uint32_t ar, uint32_t base) noexcept {
                save(sel, seg.selector);
                save(lim, seg.limit);
                save(ar, seg.attr);
                save(base, seg.base);
            };
            store_seg(l2_sregs.es, 0x0800u, 0x4800u, 0x4814u, 0x6806u);
            store_seg(l2_sregs.cs, 0x0802u, 0x4802u, 0x4816u, 0x6808u);
            store_seg(l2_sregs.ss, 0x0804u, 0x4804u, 0x4818u, 0x680au);
            store_seg(l2_sregs.ds, 0x0806u, 0x4806u, 0x481au, 0x680cu);
            store_seg(l2_sregs.fs, 0x0808u, 0x4808u, 0x481cu, 0x680eu);
            store_seg(l2_sregs.gs, 0x080au, 0x480au, 0x481eu, 0x6810u);
            store_seg(l2_sregs.ldtr, 0x080cu, 0x480cu, 0x4820u, 0x6812u);
            store_seg(l2_sregs.tr, 0x080eu, 0x480eu, 0x4822u, 0x6814u);
        }
        if (!saved || !returned(state))
            return hv_status::hw_fault;
        if (drain_l2() != hv_status::ok)
            return hv_status::hw_fault;
        hv_gprs regs = l2_gprs;
        if (!(cpu).restore_l1_host_state_from_vmcs12(state, peek, regs) || cpu.set_regs(regs) != hv_status::ok)
            return hv_status::hw_fault;
        return hv_status::ok;
    }

    hv_status vp::clear_l2(uint64_t l2_exec_vmcs_pa) noexcept {
        auto &cpu = *this;
        if (cpu.running || _nested._active)
            return hv_status::busy;
        if (!(cpu).check_unconfirmed_retired())
            return hv_status::hw_fault;
        if (l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 || l2_exec_vmcs_pa == cpu.vmcs_pa)
            return hv_status::invalid_arg;
        if ((_nested._hardware_pa && _nested._hardware_pa != l2_exec_vmcs_pa) ||
            (_nested._cleared_pa && _nested._cleared_pa != l2_exec_vmcs_pa))
            return hv_status::invalid_arg;
        // A platform grant may exist without having reached hardware, or may
        // have been cleared already. No permission to clear an unrelated PA.
        if (!_nested._hardware_pa && !_nested._cleared_pa && _nested._active_pcpu < 0)
            return destroy_ept02() ? hv_status::ok : hv_status::hw_fault;
        const int32_t target = _nested._active_pcpu >= 0 ? _nested._active_pcpu : cpu.pcpu_id;
        if (target < 0 || (cpu.pcpu_id >= 0 && cpu.pcpu_id != target))
            return hv_status::invalid_state;
        auto *slot = session::registered(target);
        if (!slot || !slot->transport.session || !slot->transport.session->cpu.active)
            return hv_status::hw_fault;
        auto &sess = *slot->transport.session;
        cpu.remote_call = {};
        cpu.remote_call.sess = &sess;
        cpu.remote_call.vmcs_pa = l2_exec_vmcs_pa;
        cpu.remote_call.skip_snapshot = true;
        const auto st = cpu.run_on_pcpu(static_cast<uint32_t>(target), &vp::vmclear_call_fn, &cpu);
        if (st != hv_status::ok || !destroy_ept02()) {
            // One retained reference covers repeated clear failures and a
            // subsequent EPT02 flush failure. Keep the PA until both succeed.
            _nested._hardware_pa = l2_exec_vmcs_pa;
            if (_nested._active_pcpu < 0) {
                _nested._active_pcpu = target;
                __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                sess.quarantined = true;
            }
            return hv_status::hw_fault;
        }
        if (_nested._active_pcpu >= 0) {
            _nested._active_pcpu = -1;
            if (!__atomic_sub_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL) && !slot->permanent_quarantine)
                sess.quarantined = false;
        }
        _nested._hardware_pa = _nested._cleared_pa = 0u;
        _nested._launched = false;
        return hv_status::ok;
    }

    hv_status vp::enter_l2(uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa, bool shadowing,
                             uint64_t shadow_pa) noexcept {
        auto &cpu = *this;
        if (cpu.running || _nested._active)
            return hv_status::busy;
        if (cpu.eptp == 0 || cpu.unconfirmed_call_token || _nested._active_pcpu >= 0 || _nested._sync_failed ||
            (_nested._hardware_pa && _nested._hardware_pa != l2_exec_vmcs_pa))
            return hv_status::invalid_state;
        if (cpu.pcpu_id < 0)
            return hv_status::not_bound;
        if (auto *slot = session::registered(cpu.pcpu_id)) {
            if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                return hv_status::invalid_state;
        }
        if (l1_vmcs_gpa == 0 || l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 ||
            l2_exec_vmcs_pa == cpu.vmcs_pa)
            return hv_status::invalid_arg;
        if (shadowing &&
            (shadow_pa == 0 || (shadow_pa & 4095u) != 0 || shadow_pa == cpu.vmcs_pa || shadow_pa == l2_exec_vmcs_pa))
            return hv_status::invalid_arg;
        if (l2_exec_vmcs_pa != _nested._cleared_pa) {
            _nested._cleared_pa = l2_exec_vmcs_pa;
            _nested._launched = false;
        }
        if (cpu.native_resume) {
            _nested._saved_l1_resume = *cpu.native_resume;
            *cpu.native_resume = _nested._launched ? 1u : 0u;
        }
        _nested._parent_l1_gpa = l1_vmcs_gpa;
        _nested._exec_pa = l2_exec_vmcs_pa;
        _nested._shadow_pa = shadowing ? shadow_pa : 0u;
        _nested._shadowing_enabled = shadowing;
        _nested._active = true;
        return hv_status::ok;
    }

    hv_status vp::invalidate_ept02() noexcept {
        auto &cpu = *this;
        if (cpu.running || _nested._active || cpu.unconfirmed_call_token || _nested._active_pcpu >= 0)
            return hv_status::busy;
        if (auto *e02 = _nested.ept02()) {
            if (e02->tree.poisoned || e02->pending() || !nested_ept_sparse_reset(&e02->tree) || e02->pending())
                return hv_status::hw_fault;
        }
        return hv_status::ok;
    }

    hv_status vp::drain_l2() noexcept {
        auto &cpu = *this;
        if (cpu.running || !cpu.check_unconfirmed_retired())
            return hv_status::busy;
        const bool was_active = _nested._active;
        if (was_active && cpu.pcpu_id >= 0 && static_cast<size_t>(cpu.pcpu_id) < kHvMaxPcpus) {
            auto &l2s = _nested._sync[static_cast<size_t>(cpu.pcpu_id)];
            if (l2s.captured_owner == &_nested && l2s.captured_vmcs02 == _nested._exec_pa)
                l2s.has_captured = false;
        }
        _nested._active = false;
        _nested._exec_pa = 0u;
        _nested._shadowing_enabled = false;
        _nested._shadow_pa = 0u;
        if (was_active && cpu.native_resume)
            *cpu.native_resume = _nested._saved_l1_resume;

        return hv_status::ok;
    }

    bool vp::nested_l2_active() const noexcept {
        const auto &cpu = *this;
        return cpu._nested._active;
    }

    // Virtual VMX state and L2 orchestration of this vCPU.
    namespace {
        constinit spin_lock g_vmcs12_lock{};
    }  // namespace

    struct vp::nested_ctx::logical_slot {
            nvmx state{};
            turn_state turn{};
            const vp::nested_ctx *owner{};
    };

    constinit vp::nested_ctx::logical_slot vp::nested_ctx::_vmcs12_slots[domain::kMaxCpus]{};

    bool vp::nested_ctx::attach_vmcs12(const platform *services) noexcept {
        if (services && (!services->acquire_vmcs02 || !services->phys_addr_bits || !services->guest_gpa_rw ||
                         !services->gva_to_gpa || (services->timer && !services->read_tsc)))
            return false;
        spin_guard lock(g_vmcs12_lock);
        if (_l1)
            return false;
        for (auto &slot : _vmcs12_slots) {
            if (!slot.owner) {
                slot.state = {};
                slot.turn = {};
                if (services) {
                    slot.turn.ops = *services;
                    slot.turn.configured = true;
                }
                slot.owner = this;
                _l1 = &slot;
                return true;
            }
        }
        return false;
    }

    void vp::nested_ctx::release_vmcs12() noexcept {
        if (!_l1)
            return;
        spin_guard lock(g_vmcs12_lock);
        _l1->state = {};
        _l1->turn = {};
        _l1->owner = nullptr;
        _l1 = nullptr;
    }

    nvmx *vp::nested_ctx::logical() noexcept {
        return _l1 ? &_l1->state : nullptr;
    }

    const nvmx *vp::nested_ctx::logical() const noexcept {
        return _l1 ? &_l1->state : nullptr;
    }

    backend::nested_handle backend::attach_nested(syle::vp &hw, const nested_plat *services) noexcept {
        // Only the kernel's trusted assembly calls this, with the typed
        // syle::vp obtained from the VMX factory, before any Guest entry.
        if (!hw.has_typed_backend() || hw.backend_vendor() != vendor)
            return {};
        auto &owner = static_cast<detail::vp_impl<backend> &>(hw).state();
        return owner._nested.attach_vmcs12(services) ? nested_handle{&owner} : nested_handle{};
    }

    namespace {
        bool map_vmx_exit_to_op(uint32_t raw_reason, backend::nested_op &out_op) noexcept {
            switch (raw_reason) {
                case 19u:
                    out_op = backend::nested_op::vmclear;
                    return true;
                case 20u:
                    out_op = backend::nested_op::vmlaunch;
                    return true;
                case 21u:
                    out_op = backend::nested_op::vmptrld;
                    return true;
                case 22u:
                    out_op = backend::nested_op::vmptrst;
                    return true;
                case 23u:
                    out_op = backend::nested_op::vmread;
                    return true;
                case 24u:
                    out_op = backend::nested_op::vmresume;
                    return true;
                case 25u:
                    out_op = backend::nested_op::vmwrite;
                    return true;
                case 26u:
                    out_op = backend::nested_op::vmxoff;
                    return true;
                case 27u:
                    out_op = backend::nested_op::vmxon;
                    return true;
                case 50u:
                    out_op = backend::nested_op::invept;
                    return true;
                case 53u:
                    out_op = backend::nested_op::invvpid;
                    return true;
                default:
                    return false;
            }
        }

        uint64_t gpr_by_index(const hv_gprs &r, unsigned idx) noexcept {
            switch (idx & 15u) {
                case 0:
                    return r.rax;
                case 1:
                    return r.rcx;
                case 2:
                    return r.rdx;
                case 3:
                    return r.rbx;
                case 4:
                    return r.rsp;
                case 5:
                    return r.rbp;
                case 6:
                    return r.rsi;
                case 7:
                    return r.rdi;
                case 8:
                    return r.r8;
                case 9:
                    return r.r9;
                case 10:
                    return r.r10;
                case 11:
                    return r.r11;
                case 12:
                    return r.r12;
                case 13:
                    return r.r13;
                case 14:
                    return r.r14;
                default:
                    return r.r15;
            }
        }

        void set_gpr_by_index(hv_gprs &r, unsigned idx, uint64_t val) noexcept {
            switch (idx & 15u) {
                case 0:
                    r.rax = val;
                    break;
                case 1:
                    r.rcx = val;
                    break;
                case 2:
                    r.rdx = val;
                    break;
                case 3:
                    r.rbx = val;
                    break;
                case 4:
                    r.rsp = val;
                    break;
                case 5:
                    r.rbp = val;
                    break;
                case 6:
                    r.rsi = val;
                    break;
                case 7:
                    r.rdi = val;
                    break;
                case 8:
                    r.r8 = val;
                    break;
                case 9:
                    r.r9 = val;
                    break;
                case 10:
                    r.r10 = val;
                    break;
                case 11:
                    r.r11 = val;
                    break;
                case 12:
                    r.r12 = val;
                    break;
                case 13:
                    r.r13 = val;
                    break;
                case 14:
                    r.r14 = val;
                    break;
                default:
                    r.r15 = val;
                    break;
            }
        }

        bool decode_vmx_mem_ea(uint32_t info, uint64_t qual, const hv_gprs &regs, uint64_t &out_ea) noexcept {
            uint64_t ea = qual;
            if ((info & (UINT32_C(1) << 27)) == 0u)
                ea += gpr_by_index(regs, (info >> 23) & 15u);
            if ((info & (UINT32_C(1) << 22)) == 0u)
                ea += gpr_by_index(regs, (info >> 18) & 15u) << (info & 3u);
            const unsigned addr_sz = (info >> 7) & 7u;
            if (addr_sz == 1u)
                ea &= UINT64_C(0xffffffff);
            else if (addr_sz == 0u)
                ea &= UINT64_C(0xffff);
            out_ea = ea;
            return true;
        }

    }  // namespace

    bool vp::nested_ctx::confirm_hardware_entry() noexcept {
        _launched = true;
        if (!_l1 || !_l1->turn.entry_pending)
            return true;
        if (!vmcs_entry_commit())
            return false;
        _l1->turn.entry_pending = false;
        return true;
    }

    hv_status vp::consume_exit(hv_exit &ex) noexcept {
        if (!_nested._l1 || !_nested._l1->turn.configured || ex.reason == exit_reason::none ||
            (!_nested._active && ex.reason != exit_reason::nested))
            return hv_status::ok;
        auto &turn = _nested._l1->turn;
        const auto result = _nested._active ? handle_l2_exit(turn, ex) : handle_l1_instruction(turn, ex);
        if (result == hv_status::ok) {
            // Already consumed on the bound core. No MMIO/PIO/ticket may
            // escape into VM, even when the original L2 exit was I/O.
            ex = {};
            ex.reason = exit_reason::none;
        }
        return result;
    }

    bool vp::vmcs12_peek_cb(const void *state, uint32_t field, uint64_t &val) noexcept {
        const auto *n = static_cast<const vp *>(state);
        return n ? n->_nested.vmcs_peek(field, val) : false;
    }

    bool vp::vmcs12_exit_store_cb(void *state, uint32_t field, uint64_t val) noexcept {
        auto *n = static_cast<vp *>(state);
        return n ? n->_nested.vmcs_exit_store(field, val) : false;
    }

    uint64_t vp::vmcs12_current_gpa_cb(const void *state) noexcept {
        const auto *n = static_cast<const vp *>(state);
        return n ? n->_nested.vmcs_current_gpa() : 0u;
    }

    bool vp::vmcs12_return_from_l2_cb(void *state) noexcept {
        auto *n = static_cast<vp *>(state);
        return n ? n->_nested.vmcs_return_from_l2() : false;
    }

    hv_status vp::handle_l2_exit(turn_state &turn, const hv_exit &ex) noexcept {
        const auto finish_l2 = [&]() noexcept {
            return reflect_l2(ex, this, vmcs12_peek_cb, vmcs12_exit_store_cb, vmcs12_current_gpa_cb,
                              vmcs12_return_from_l2_cb);
        };
        if ((ex.raw_reason & UINT32_C(0x80000000)) != 0u) {
            turn.timer_armed = false;
            if (turn.entry_pending) {
                if (!_nested.vmcs_failed_entry_finish(ex.raw_reason, ex.qual) &&
                    !_nested.vmcs_failed_entry_reflect(ex.raw_reason, ex.qual))
                    return hv_status::hw_fault;
                turn.entry_pending = false;
            } else {
                // Internal timer resumes have no pending virtual instruction
                // whose failure can be reflected to L1.
                return hv_status::hw_fault;
            }
            return finish_l2();
        }
        if (turn.timer_armed) {
            if (ex.raw_reason == 52u && turn.ops.read_tsc) {
                const uint64_t now_tsc = turn.ops.read_tsc();
                if (now_tsc < turn.timer_deadline) {
                    const uint64_t ticks = nested_ticks(turn.ops.extended, turn.timer_deadline, now_tsc,
                                                        backend::kDefaultNestedTimerShift);
                    hv_gprs gprs{};
                    hv_sregs sregs{};
                    uint32_t activity = 0;
                    uint32_t intr = 0;
                    if (get_l2(gprs, sregs, &activity, &intr) == hv_status::ok &&
                        resume_timer_slice(turn.vmcs02_grant, gprs, sregs, activity, intr, ticks) == hv_status::ok)
                        return hv_status::ok;
                    turn.timer_armed = false;
                    return hv_status::hw_fault;
                }
            }
            turn.timer_armed = false;
        }
        return finish_l2();
    }

    hv_status vp::handle_l1_instruction(turn_state &turn, const hv_exit &ex) noexcept {
        auto &cpu = *this;
        /* L1 VMX instruction handling & L2 entry orchestration */
        hv_gprs regs{};
        if (cpu.get_regs(regs) != hv_status::ok)
            return hv_status::hw_fault;
        logical_op op = logical_op::vmxon;
        if (!map_vmx_exit_to_op(ex.raw_reason, op)) {
            regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
            regs.rip += ex.insn_len;
            return cpu.set_regs(regs);
        }
        hv_sregs l1_sregs{};
        if (cpu.get_sregs(l1_sregs) != hv_status::ok)
            return hv_status::hw_fault;
        uint64_t operand = ex.guest_phys ? ex.guest_phys : regs.rax;
        uint64_t vmwrite_mem_val = regs.rax;
        bool vmread_to_mem = false;
        uint64_t vmread_mem_gpa = 0u;
        unsigned vmread_reg_dst = 0u;
        bool vmptrst_to_mem = false;
        uint64_t vmptrst_mem_gpa = 0u;
        unsigned vmwrite_field_reg = 2u; /* rdx */
        if (ex.insn_len == 0u || ex.insn_len > 15u)
            return hv_status::hw_fault;
        if (ex.insn_info == 0u && (op == logical_op::vmread || op == logical_op::vmwrite || op == logical_op::vmptrst))
            return hv_status::hw_fault;
        if (ex.insn_info != 0u) {
            if (op == logical_op::vmread || op == logical_op::vmwrite) {
                vmwrite_field_reg = (ex.insn_info >> 28) & 15u;
                vmread_reg_dst = (ex.insn_info >> 3) & 15u;
                if ((ex.insn_info & (UINT32_C(1) << 10)) == 0u) {
                    uint64_t ea = 0u, gpa = 0u;
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(turn.ops.mem_context, l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                        return hv_status::hw_fault;
                    if (op == logical_op::vmwrite) {
                        if (!turn.ops.guest_gpa_rw(turn.ops.mem_context, gpa, &vmwrite_mem_val, 8u, false))
                            return hv_status::hw_fault;
                    } else {
                        vmread_to_mem = true;
                        vmread_mem_gpa = gpa;
                    }
                } else if (op == logical_op::vmwrite) {
                    vmwrite_mem_val = gpr_by_index(regs, vmread_reg_dst);
                }
            } else if (op == logical_op::vmptrst) {
                uint64_t ea = 0u, gpa = 0u;
                if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                    !turn.ops.gva_to_gpa(turn.ops.mem_context, l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                    return hv_status::hw_fault;
                vmptrst_to_mem = true;
                vmptrst_mem_gpa = gpa;
            } else if (op == logical_op::vmxon || op == logical_op::vmptrld || op == logical_op::vmclear) {
                uint64_t ea = 0u, gpa = 0u;
                uint64_t mem_op = 0u;
                if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                    !turn.ops.gva_to_gpa(turn.ops.mem_context, l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                    !turn.ops.guest_gpa_rw(turn.ops.mem_context, gpa, &mem_op, 8u, false))
                    return hv_status::hw_fault;
                operand = mem_op;
            }
        }
        if (op == logical_op::vmxon && (!turn.initialized || !_nested.vmcs_has_root())) {
            const uint64_t init_vmcs = (operand == UINT64_C(0x1000)) ? UINT64_C(0x2000) : UINT64_C(0x1000);
            if (!_nested.vmcs_init(operand, init_vmcs, turn.ops.phys_addr_bits())) {
                regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
                regs.rip += ex.insn_len;
                return cpu.set_regs(regs);
            }
            turn.initialized = true;
        }
        if ((op == logical_op::vmclear || op == logical_op::vmptrld) && turn.initialized &&
            _nested.vmcs_can_bind_cleared(operand)) {
            (void)_nested.vmcs_bind_cleared(operand);
        }
        if (op == logical_op::invept || op == logical_op::invvpid) {
            bool valid = false;
            if (op == logical_op::invept) {
                if (ex.insn_info != 0u) {
                    const uint64_t invept_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(turn.ops.mem_context, l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !turn.ops.guest_gpa_rw(turn.ops.mem_context, gpa, desc, sizeof(desc), false))
                        return hv_status::hw_fault;
                    const int ist =
                        nested_local_invept_check_allcontexts(invept_type, desc[0], desc[1], turn.ops.phys_addr_bits());
                    if (ist == NESTED_LOCAL_INVEPT_UNSUPPORTED)
                        return hv_status::hw_fault;
                    valid = (ist == NESTED_LOCAL_INVEPT_OK);
                } else {
                    if (regs.rcx != 1u && regs.rcx != 2u)
                        return hv_status::hw_fault;
                    valid = true;
                }
                if (valid && invalidate_ept02() != hv_status::ok)
                    return hv_status::hw_fault;
            } else {
                if (ex.insn_info != 0u) {
                    const uint64_t invvpid_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    if (invvpid_type > 3u)
                        return hv_status::hw_fault;
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(turn.ops.mem_context, l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !turn.ops.guest_gpa_rw(turn.ops.mem_context, gpa, desc, sizeof(desc), false))
                        return hv_status::hw_fault;
                    const uint64_t vpid = desc[0];
                    const uint64_t linear = desc[1];
                    const bool canonical = (linear + (UINT64_C(1) << 47)) < (UINT64_C(1) << 48);
                    valid =
                        ((vpid >> 16) == 0u) && (invvpid_type == 2u || vpid != 0u) && (invvpid_type != 0u || canonical);
                } else {
                    if (regs.rcx > 3u)
                        return hv_status::hw_fault;
                    valid = true;
                }
            }
            uint64_t out_flags = regs.rflags;
            bool out_ud = false;
            (void)_nested.vmcs_invept_result(valid, regs.rflags, out_flags, out_ud);
            if (out_ud) {
                hv_event ev{};
                ev.type = event_type::hw_exception;
                ev.vector = 6u;
                return cpu.inject_event(ev);
            }
            regs.rflags = out_flags;
            regs.rip += ex.insn_len;
            return cpu.set_regs(regs);
        }
        const uint64_t req_field = (ex.insn_info != 0u && (op == logical_op::vmread || op == logical_op::vmwrite))
                                       ? gpr_by_index(regs, vmwrite_field_reg)
                                       : regs.rdx;
        const uint64_t req_value = (op == logical_op::vmwrite) ? vmwrite_mem_val : regs.rax;
        uint64_t res_value = 0u;
        uint64_t res_flags = regs.rflags;
        const logical_status exec_st =
            _nested.vmcs_execute(op, operand, req_field, req_value, regs.rflags, res_value, res_flags);
        if (exec_st == logical_status::success && op == logical_op::vmxoff)
            turn.initialized = false;
        if (exec_st == logical_status::entry_request) {
            if (!turn.vmcs02_grant) {
                uint64_t hpa = 0;
                void *va = nullptr;
                auto *core = session::registered(cpu.pcpu_id);
                // The revision is the one validated for this physical core's
                // live VMXON session. VM never writes a VMCS revision id.
                if (!core || !core->transport.session || !core->transport.session->cpu.active ||
                    !turn.ops.acquire_vmcs02(turn.ops.vmcs02_context, hpa, va) || !va || !hpa || (hpa & 4095u) != 0u) {
                    regs.rflags = _nested.vmcs_entry_fail(7u, regs.rflags);
                    regs.rip += ex.insn_len;
                    return cpu.set_regs(regs);
                }
                *static_cast<uint32_t *>(va) =
                    static_cast<uint32_t>(core->transport.session->basic & UINT64_C(0x7fffffff));
                turn.vmcs02_grant = hpa;
            }
            if (prepare_entry(turn, regs, l1_sregs) == hv_status::ok) {
                turn.entry_pending = true;
                turn.saved_rflags = regs.rflags;
                turn.entry_insn_len = ex.insn_len;
                return hv_status::ok;
            }
            turn.timer_armed = false;
            turn.timer_deadline = 0u;
            if (cpu.unconfirmed_call_token || _nested._active_pcpu >= 0) {
                // No proven L1 selection. Do not publish VMfail or advance RIP.
                (void)_nested.vmcs_entry_cancel();
                return hv_status::hw_fault;
            }
            regs.rflags = _nested.vmcs_entry_fail(7u, regs.rflags);
            regs.rip += ex.insn_len;
            return cpu.set_regs(regs);
        }
        if (exec_st == logical_status::fault_ud || exec_st == logical_status::fault_gp) {
            hv_event ev{};
            ev.type = event_type::hw_exception;
            ev.vector = (exec_st == logical_status::fault_ud) ? 6u : 13u;
            ev.has_error_code = (exec_st == logical_status::fault_gp);
            ev.error_code = 0u;
            return cpu.inject_event(ev);
        }
        if (exec_st == logical_status::success && op == logical_op::invept && invalidate_ept02() != hv_status::ok)
            return hv_status::hw_fault;
        if (exec_st == logical_status::success && op == logical_op::vmptrst && vmptrst_to_mem) {
            if (!turn.ops.guest_gpa_rw(turn.ops.mem_context, vmptrst_mem_gpa, &res_value, 8u, true))
                return hv_status::hw_fault;
        }
        if (exec_st == logical_status::success && op == logical_op::vmread) {
            if (ex.insn_info != 0u) {
                if (vmread_to_mem) {
                    if (!turn.ops.guest_gpa_rw(turn.ops.mem_context, vmread_mem_gpa, &res_value, 8u, true))
                        return hv_status::hw_fault;
                } else {
                    set_gpr_by_index(regs, vmread_reg_dst, res_value);
                }
            } else {
                regs.rax = res_value;
            }
        }
        regs.rflags = res_flags;
        regs.rip += ex.insn_len;
        return cpu.set_regs(regs);
    }

    bool vp::recover_entry_fault(syle::vp *hw, const hv_exit &ex) noexcept {
        if (!_nested._l1 || !_nested._l1->turn.entry_pending)
            return false;
        // This hook still runs synchronously on the BSP/AP that completed
        // STEP, after the generic transition returns. It must not retry
        // or advance a turn whose native entry is not known-rejected.
        auto &turn = _nested._l1->turn;
        if (!hw || !hw->has_typed_backend() || hw->backend_vendor() != backend::vendor ||
            &static_cast<detail::vp_impl<backend> &>(*hw).state() != this ||
            hw->drain_nested_l2() != hv_status::ok)
            return false;
        turn.timer_armed = false;
        turn.timer_deadline = 0u;
        bool recovered = false;
        uint64_t fail_flags = turn.saved_rflags;
        if ((ex.valid_fields & kHvExitValidVmentryRejected) != 0u &&
            _nested.vmcs_entry_fail_status(7u, turn.saved_rflags, fail_flags)) {
            hv_gprs l1_regs{};
            if (hw->get_regs(l1_regs) == hv_status::ok) {
                l1_regs.rflags = fail_flags;
                l1_regs.rip += turn.entry_insn_len;
                recovered = hw->set_regs(l1_regs) == hv_status::ok;
            }
        } else {
            (void)_nested.vmcs_entry_cancel();
        }
        turn.entry_pending = false;
        return recovered;
    }

    void vp::nested_ctx::on_quiesce(bool drained_l2) noexcept {
        if (!_l1 || _active)
            return;
        _l1->turn.timer_armed = false;
        _l1->turn.timer_deadline = 0u;
        if (drained_l2 && vmcs_running())
            (void)vmcs_return_from_l2();
        if (_l1->turn.entry_pending) {
            (void)vmcs_entry_cancel();
            _l1->turn.entry_pending = false;
        }
    }

    bool backend::recover_nested_entry(nested_handle handle, syle::vp *hw, const hv_exit &ex) noexcept {
        return handle._owner && handle._owner->recover_entry_fault(hw, ex);
    }

    void backend::quiesce_nested(nested_handle handle, bool drained_l2) noexcept {
        if (handle._owner)
            handle._owner->_nested.on_quiesce(drained_l2);
    }

    void vp::nested_ctx::read_l2_controls(hv_nested_l2_ctx &ctx) const noexcept {
        uint64_t val = 0u;
        if (vmcs_peek(0x4000u, val)) {
            ctx.pin_controls = static_cast<uint32_t>(val);
            ctx.has_controls = true;
        }
        if (vmcs_peek(0x4002u, val)) {
            ctx.proc_controls = static_cast<uint32_t>(val);
            ctx.has_controls = true;
        }
        if (vmcs_peek(0x401eu, val)) {
            ctx.proc_controls2 = static_cast<uint32_t>(val);
            ctx.has_controls = true;
        }
        if (vmcs_peek(0x400cu, val)) {
            ctx.exit_controls = static_cast<uint32_t>(val);
            ctx.has_controls = true;
        }
        if (vmcs_peek(0x4012u, val)) {
            ctx.entry_controls = static_cast<uint32_t>(val);
            ctx.has_controls = true;
        }
        if (vmcs_peek(0x4004u, val))
            ctx.exception_bitmap = static_cast<uint32_t>(val);
        if (vmcs_peek(0x6000u, val))
            ctx.cr0_mask = val;
        if (vmcs_peek(0x6002u, val))
            ctx.cr4_mask = val;
        if (vmcs_peek(0x6004u, val))
            ctx.cr0_read_shadow = val;
        else
            ctx.cr0_read_shadow = ctx.sregs.cr0;
        if (vmcs_peek(0x6006u, val))
            ctx.cr4_read_shadow = val;
        else
            ctx.cr4_read_shadow = ctx.sregs.cr4;
        if (vmcs_peek(0x201au, val) && val != 0u) {
            ctx.eptp = val;
            ctx.has_eptp = true;
        }
    }

    hv_status vp::prepare_entry(turn_state &turn, const hv_gprs &gprs, const hv_sregs &sregs) noexcept {
        hv_nested_l2_ctx ctx{};
        ctx.gprs = gprs;
        ctx.sregs = sregs;
        _nested.read_l2_controls(ctx);
        uint64_t val = 0u;
        if (_nested.vmcs_peek(0x681eu, val))
            ctx.gprs.rip = val;
        if (_nested.vmcs_peek(0x681cu, val))
            ctx.gprs.rsp = val;
        if (_nested.vmcs_peek(0x6820u, val) && val != 0u)
            ctx.gprs.rflags = val | 0x2u;
        if (_nested.vmcs_peek(0x6800u, val) && val != 0u)
            ctx.sregs.cr0 = val;
        if (_nested.vmcs_peek(0x6802u, val) && val != 0u)
            ctx.sregs.cr3 = val;
        if (_nested.vmcs_peek(0x6804u, val) && val != 0u)
            ctx.sregs.cr4 = val;
        // VMCS12 fields are always readable, even when L1 elected not to
        // load them. Mirror IA-32e guest mode into the forced VMCS02 EFER load.
        if ((ctx.entry_controls & (UINT32_C(1) << 15)) && _nested.vmcs_peek(kVmcsGuestEfer, val))
            ctx.sregs.efer = val;
        else if (ctx.entry_controls & (UINT32_C(1) << 9))
            ctx.sregs.efer |= UINT64_C(0x500);
        else
            ctx.sregs.efer &= ~UINT64_C(0x500);
        if (_nested.vmcs_peek(0x681au, val))
            ctx.sregs.dr7 = val;
        if (_nested.vmcs_peek(0x482au, val))
            ctx.sregs.sysenter_cs = static_cast<uint32_t>(val);
        if (_nested.vmcs_peek(0x6824u, val))
            ctx.sregs.sysenter_esp = val;
        if (_nested.vmcs_peek(0x6826u, val))
            ctx.sregs.sysenter_eip = val;
        auto load_seg = [&](hv_seg &seg, uint32_t sel, uint32_t lim, uint32_t ar, uint32_t base) noexcept {
            if (_nested.vmcs_peek(sel, val))
                seg.selector = static_cast<uint16_t>(val);
            if (_nested.vmcs_peek(lim, val))
                seg.limit = static_cast<uint32_t>(val);
            if (_nested.vmcs_peek(ar, val) && val != 0u)
                seg.attr = static_cast<uint32_t>(val);
            if (_nested.vmcs_peek(base, val))
                seg.base = val;
        };
        load_seg(ctx.sregs.es, 0x0800u, 0x4800u, 0x4814u, 0x6806u);
        load_seg(ctx.sregs.cs, 0x0802u, 0x4802u, 0x4816u, 0x6808u);
        load_seg(ctx.sregs.ss, 0x0804u, 0x4804u, 0x4818u, 0x680au);
        load_seg(ctx.sregs.ds, 0x0806u, 0x4806u, 0x481au, 0x680cu);
        load_seg(ctx.sregs.fs, 0x0808u, 0x4808u, 0x481cu, 0x680eu);
        load_seg(ctx.sregs.gs, 0x080au, 0x480au, 0x481eu, 0x6810u);
        load_seg(ctx.sregs.ldtr, 0x080cu, 0x480cu, 0x4820u, 0x6812u);
        load_seg(ctx.sregs.tr, 0x080eu, 0x480eu, 0x4822u, 0x6814u);
        if (_nested.vmcs_peek(0x6816u, val))
            ctx.sregs.gdt_base = val;
        if (_nested.vmcs_peek(0x4810u, val))
            ctx.sregs.gdt_limit = static_cast<uint16_t>(val);
        if (_nested.vmcs_peek(0x6818u, val))
            ctx.sregs.idt_base = val;
        if (_nested.vmcs_peek(0x4812u, val))
            ctx.sregs.idt_limit = static_cast<uint16_t>(val);
        if (_nested.vmcs_peek(0x4826u, val))
            ctx.activity_state = static_cast<uint32_t>(val);
        if (_nested.vmcs_peek(0x4824u, val))
            ctx.interruptibility = static_cast<uint32_t>(val);
        if (_nested.vmcs_peek(0x4016u, val) && (val & (UINT64_C(1) << 31)) != 0u) {
            ctx.entry_intr_info = static_cast<uint32_t>(val);
            if (_nested.vmcs_peek(0x4018u, val))
                ctx.entry_err_code = static_cast<uint32_t>(val);
            if (_nested.vmcs_peek(0x401au, val))
                ctx.entry_insn_len = static_cast<uint32_t>(val);
            ctx.has_entry_intr = true;
        }
        turn.timer_armed = false;
        turn.timer_deadline = 0u;
        if (turn.ops.timer && turn.ops.read_tsc && (ctx.pin_controls & (UINT32_C(1) << 6)) != 0u) {
            uint64_t l1_timer = 0u;
            (void)_nested.vmcs_peek(0x482eu, l1_timer);
            const uint64_t now_tsc = turn.ops.read_tsc();
            const uint64_t delta_tsc = (l1_timer & UINT64_C(0xffffffff)) << backend::kDefaultNestedTimerShift;
            turn.timer_armed = true;
            turn.timer_deadline = delta_tsc > UINT64_MAX - now_tsc ? UINT64_MAX : now_tsc + delta_tsc;
            ctx.preempt_timer = static_cast<uint32_t>(
                nested_ticks(turn.ops.extended, turn.timer_deadline, now_tsc, backend::kDefaultNestedTimerShift));
            ctx.has_preempt_timer = true;
        }
        const uint64_t vmcs12 = _nested.vmcs_current_gpa();
        const auto sync = sync_l2_ctx(turn.vmcs02_grant, ctx);
        return sync == hv_status::ok ? enter_l2(vmcs12, turn.vmcs02_grant, false, 0u) : sync;
    }

    hv_status vp::resume_timer_slice(uint64_t vmcs02, const hv_gprs &gprs, const hv_sregs &sregs, uint32_t activity,
                                       uint32_t interruptibility, uint64_t ticks) noexcept {
        hv_nested_l2_ctx ctx{};
        ctx.gprs = gprs;
        ctx.sregs = sregs;
        ctx.activity_state = activity;
        ctx.interruptibility = interruptibility;
        _nested.read_l2_controls(ctx);
        ctx.preempt_timer = static_cast<uint32_t>(ticks);
        ctx.has_preempt_timer = true;
        const uint64_t vmcs12 = _nested.vmcs_current_gpa();
        const auto drain = drain_l2();
        if (drain != hv_status::ok)
            return drain;
        const auto sync = sync_l2_ctx(vmcs02, ctx);
        return sync == hv_status::ok ? enter_l2(vmcs12, vmcs02, false, 0u) : sync;
    }

    bool vp::nested_ctx::vmcs_init(uint64_t on_region, uint64_t vmcs_region, uint32_t phys_bits) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_init(n, on_region, vmcs_region, phys_bits);
    }

    bool vp::nested_ctx::vmcs_running() const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->running;
    }

    bool vp::nested_ctx::vmcs_entry_fail_status(uint32_t error, uint64_t rflags, uint64_t &out_flags) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        const auto fres = nvmx_entry_fail(n, error, rflags);
        out_flags = fres.flags;
        return fres.status == NVMX_FAIL_VALID || fres.status == NVMX_FAIL_INVALID;
    }

    bool vp::nested_ctx::vmcs_has_root() const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->root;
    }

    bool vp::nested_ctx::vmcs_can_bind_cleared(uint64_t operand) const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->root && !n->active && n->current == NVMX_NONE && operand != n->vmcs_region;
    }

    bool vp::nested_ctx::vmcs_bind_cleared(uint64_t operand) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_bind_cleared(n, operand, nullptr);
    }

    uint64_t vp::nested_ctx::vmcs_current_gpa() const noexcept {
        const auto *n = logical();
        if (!n)
            return 0u;
        return (n->current != NVMX_NONE) ? n->current : n->vmcs_region;
    }

    bool vp::nested_ctx::vmcs_peek(uint32_t field, uint64_t &val) const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return nvmx_peek(n, field, &val);
    }

    bool vp::nested_ctx::vmcs_exit_store(uint32_t field, uint64_t val) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_exit_store(n, field, val);
    }

    bool vp::nested_ctx::vmcs_failed_entry_finish(uint32_t reason, uint64_t qual) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_failed_entry_finish(n, reason, qual);
    }

    bool vp::nested_ctx::vmcs_failed_entry_reflect(uint32_t reason, uint64_t qual) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_failed_entry_reflect(n, reason, qual);
    }

    bool vp::nested_ctx::vmcs_entry_cancel() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_entry_cancel(n);
    }

    bool vp::nested_ctx::vmcs_entry_commit() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_entry_commit(n);
    }

    bool vp::nested_ctx::vmcs_return_from_l2() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_return_from_l2(n);
    }

    bool vp::nested_ctx::vmcs_invept_result(bool valid, uint64_t rflags, uint64_t &out_flags, bool &out_ud) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        const auto res = nvmx_invept_result(n, valid, rflags);
        out_flags = res.flags;
        out_ud = (res.status == NVMX_FAULT_UD);
        return true;
    }

    uint64_t vp::nested_ctx::vmcs_entry_fail(uint32_t error, uint64_t rflags) noexcept {
        auto *n = logical();
        if (!n)
            return 0u;
        return nvmx_entry_fail(n, error, rflags).flags;
    }

    vp::nested_ctx::logical_status vp::nested_ctx::vmcs_execute(logical_op op, uint64_t operand, uint64_t field,
                                                                    uint64_t value, uint64_t flags, uint64_t &out_value,
                                                                    uint64_t &out_flags) noexcept {
        auto *n = logical();
        if (!n)
            return logical_status::unsupported;
        nvmx_request req{};
        req.op = static_cast<enum nvmx_op>(static_cast<uint32_t>(op));
        req.operand = operand;
        req.field = field;
        req.value = value;
        req.flags = flags;
        req.region_revision = NVMX_REVISION;
        const auto res = nvmx_execute(n, req);
        out_value = res.value;
        out_flags = res.flags;
        switch (res.status) {
            case NVMX_SUCCESS:
                return logical_status::success;
            case NVMX_FAIL_INVALID:
                return logical_status::fail_invalid;
            case NVMX_FAIL_VALID:
                return logical_status::fail_valid;
            case NVMX_FAULT_UD:
                return logical_status::fault_ud;
            case NVMX_FAULT_GP:
                return logical_status::fault_gp;
            case NVMX_UNSUPPORTED:
                return logical_status::unsupported;
            case NVMX_ENTRY_REQUEST:
                return logical_status::entry_request;
            default:
                return logical_status::unsupported;
        }
    }

    bool backend::nested_capability_msr(uint32_t msr, bool extended_profile, bool vmx_timer_enabled,
                                        uint64_t &val) noexcept {
        static_assert(backend::kDefaultNestedTimerShift == SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT,
                      "kDefaultNestedTimerShift mismatch");
        vmx_nested_caps_config cfg{};
        cfg.extended_profile = extended_profile;
        cfg.vmx_timer_enabled = vmx_timer_enabled;
        cfg.timer_shift = vmx_timer_enabled ? SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT : 0u;
        return vmx_nested_capability_msr(msr, &cfg, &val);
    }

    bool backend::read_nested_msr(void *ctx, uint32_t msr, uint64_t &val) noexcept {
        const auto *n = static_cast<const vp *>(ctx);
        bool extended = false, timer = false;
        if (!n || !n->_nested.runtime_profile(extended, timer))
            return false;
        if (msr == 0x3au) {
            val = UINT64_C(0x5);
            return true;
        }
        return nested_capability_msr(msr, extended, timer, val);
    }

    bool vp::nested_ctx::runtime_profile(bool &extended, bool &timer) const noexcept {
        if (!_l1 || !_l1->turn.configured)
            return false;
        extended = _l1->turn.ops.extended;
        timer = _l1->turn.ops.timer;
        return true;
    }

}  // namespace syle::vmx
