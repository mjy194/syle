#include "orchestrator.hpp"

namespace syle {

    namespace {

        bool map_vmx_exit_to_op(uint32_t raw_reason, nested_vmx_op &out_op) noexcept {
            switch (raw_reason) {
                case 19u: out_op = nested_vmx_op::vmclear; return true;
                case 20u: out_op = nested_vmx_op::vmlaunch; return true;
                case 21u: out_op = nested_vmx_op::vmptrld; return true;
                case 22u: out_op = nested_vmx_op::vmptrst; return true;
                case 23u: out_op = nested_vmx_op::vmread; return true;
                case 24u: out_op = nested_vmx_op::vmresume; return true;
                case 25u: out_op = nested_vmx_op::vmwrite; return true;
                case 26u: out_op = nested_vmx_op::vmxoff; return true;
                case 27u: out_op = nested_vmx_op::vmxon; return true;
                case 50u: out_op = nested_vmx_op::invept; return true;
                case 53u: out_op = nested_vmx_op::invvpid; return true;
                default: return false;
            }
        }

        uint64_t gpr_by_index(const hv_gprs &r, unsigned idx) noexcept {
            switch (idx & 15u) {
                case 0: return r.rax;
                case 1: return r.rcx;
                case 2: return r.rdx;
                case 3: return r.rbx;
                case 4: return r.rsp;
                case 5: return r.rbp;
                case 6: return r.rsi;
                case 7: return r.rdi;
                case 8: return r.r8;
                case 9: return r.r9;
                case 10: return r.r10;
                case 11: return r.r11;
                case 12: return r.r12;
                case 13: return r.r13;
                case 14: return r.r14;
                default: return r.r15;
            }
        }

        void set_gpr_by_index(hv_gprs &r, unsigned idx, uint64_t val) noexcept {
            switch (idx & 15u) {
                case 0: r.rax = val; break;
                case 1: r.rcx = val; break;
                case 2: r.rdx = val; break;
                case 3: r.rbx = val; break;
                case 4: r.rsp = val; break;
                case 5: r.rbp = val; break;
                case 6: r.rsi = val; break;
                case 7: r.rdi = val; break;
                case 8: r.r8 = val; break;
                case 9: r.r9 = val; break;
                case 10: r.r10 = val; break;
                case 11: r.r11 = val; break;
                case 12: r.r12 = val; break;
                case 13: r.r13 = val; break;
                case 14: r.r14 = val; break;
                default: r.r15 = val; break;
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

    void nested_vcpu_orchestrator::bind(const nested_backend_ops &backend_ops) noexcept {
        *this = {};
        ops = backend_ops;
    }

    bool nested_vcpu_orchestrator::read_msr(uint32_t msr, uint64_t &val) const noexcept {
        if (msr == 0x3au) {
            val = UINT64_C(0x5); /* Lock | Enable VMX outside SMX */
            return true;
        }
        if (!ops.capability_msr)
            return false;
        return ops.capability_msr(msr, ops.extended_profile, ops.vmx_timer, val);
    }

    exit_act nested_vcpu_orchestrator::handle_exit(vcpu &vc, const hv_exit &ex) noexcept {
        if (!vc.hw() || !ops.vmcs_ctx || !ops.vmcs_peek || !ops.vmcs_exit_store || !ops.vmcs_execute)
            return exit_act::fault;

        /* VM retains entry/timer coordination for this slice. Architecture-
         * specific exit writeback and restoring the actual L1 CPU state are
         * owned by the existing typed HVCPU backend, under its transition. */
        if (vc.hw()->nested_l2_active()) {
            const auto finish_l2 = [&]() noexcept {
                const auto st = vc.hw()->finish_nested_l2(ex, ops.vmcs_ctx, ops.vmcs_peek, ops.vmcs_exit_store,
                                                         ops.vmcs_current_gpa, ops.vmcs_return_from_l2);
                return st == hv_status::ok ? exit_act::cont : exit_act::fault;
            };
            const bool vmentry_failed = (ex.raw_reason & UINT32_C(0x80000000)) != 0u;
            if (vmentry_failed) {
                timer_enabled = false;
                if (entry_pending) {
                    if (!ops.vmcs_failed_entry_finish(ops.vmcs_ctx, ex.raw_reason, ex.qual) &&
                        !ops.vmcs_failed_entry_reflect(ops.vmcs_ctx, ex.raw_reason, ex.qual)) {
                        (void)ops.vmcs_entry_cancel(ops.vmcs_ctx);
                    }
                    entry_pending = false;
                }
                return finish_l2();
            }
            if (entry_pending) {
                (void)ops.vmcs_entry_commit(ops.vmcs_ctx);
                entry_pending = false;
            }
            if (timer_enabled) {
                if (ex.raw_reason == 52u && ops.read_tsc && ops.preempt_ticks) {
                    const uint64_t now_tsc = ops.read_tsc();
                    if (now_tsc < timer_deadline) {
                        uint64_t ticks = 0u;
                        hv_gprs l2_gprs{};
                        hv_sregs l2_sregs{};
                        uint32_t l2_act = 0u, l2_intr = 0u;
                        if (ops.preempt_ticks(ops.extended_profile, true, timer_deadline, now_tsc, ticks) &&
                            vc.hw()->get_nested_l2_state(l2_gprs, l2_sregs, &l2_act, &l2_intr) == hv_status::ok) {
                            const hvcpu::nested_entry_source source{ops.vmcs_ctx, ops.vmcs_peek,
                                                                    ops.vmcs_current_gpa};
                            if (vc.hw()->resume_timed_nested_entry(l2_vmcs_hpa, l2_gprs, l2_sregs,
                                                                   l2_act, l2_intr, ticks, source) == hv_status::ok) {
                                return exit_act::cont;
                            }
                        }
                        timer_enabled = false;
                        return exit_act::fault;
                    }
                }
                timer_enabled = false;
            }
            return finish_l2();
        }

        /* L1 VMX instruction handling & L2 entry orchestration */
        hv_gprs regs{};
        if (vc.hw()->get_regs(regs) != hv_status::ok)
            return exit_act::fault;
        nested_vmx_op op = nested_vmx_op::vmxon;
        if (!map_vmx_exit_to_op(ex.raw_reason, op)) {
            regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
            regs.rip += ex.insn_len;
            (void)vc.hw()->set_regs(regs);
            return exit_act::cont;
        }
        hv_sregs l1_sregs{};
        (void)vc.hw()->get_sregs(l1_sregs);
        uint64_t operand = ex.guest_phys ? ex.guest_phys : regs.rax;
        uint64_t vmwrite_mem_val = regs.rax;
        bool vmread_to_mem = false;
        uint64_t vmread_mem_gpa = 0u;
        unsigned vmread_reg_dst = 0u;
        bool vmptrst_to_mem = false;
        uint64_t vmptrst_mem_gpa = 0u;
        unsigned vmwrite_field_reg = 2u; /* rdx */
        if (ex.insn_len == 0u || ex.insn_len > 15u)
            return exit_act::fault;
        if (ex.insn_info == 0u &&
            (op == nested_vmx_op::vmread || op == nested_vmx_op::vmwrite || op == nested_vmx_op::vmptrst))
            return exit_act::fault;
        if (ex.insn_info != 0u) {
            if (op == nested_vmx_op::vmread || op == nested_vmx_op::vmwrite) {
                vmwrite_field_reg = (ex.insn_info >> 28) & 15u;
                vmread_reg_dst = (ex.insn_info >> 3) & 15u;
                if ((ex.insn_info & (UINT32_C(1) << 10)) == 0u) {
                    uint64_t ea = 0u, gpa = 0u;
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                        return exit_act::fault;
                    if (op == nested_vmx_op::vmwrite) {
                        if (!ops.guest_gpa_rw(gpa, &vmwrite_mem_val, 8u, false))
                            return exit_act::fault;
                    } else {
                        vmread_to_mem = true;
                        vmread_mem_gpa = gpa;
                    }
                } else if (op == nested_vmx_op::vmwrite) {
                    vmwrite_mem_val = gpr_by_index(regs, vmread_reg_dst);
                }
            } else if (op == nested_vmx_op::vmptrst) {
                uint64_t ea = 0u, gpa = 0u;
                if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                    !ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                    return exit_act::fault;
                vmptrst_to_mem = true;
                vmptrst_mem_gpa = gpa;
            } else if (op == nested_vmx_op::vmxon || op == nested_vmx_op::vmptrld || op == nested_vmx_op::vmclear) {
                uint64_t ea = 0u, gpa = 0u;
                uint64_t mem_op = 0u;
                if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                    !ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                    !ops.guest_gpa_rw(gpa, &mem_op, 8u, false))
                    return exit_act::fault;
                operand = mem_op;
            }
        }
        if (op == nested_vmx_op::vmxon && (!initialized || !ops.vmcs_has_root(ops.vmcs_ctx))) {
            const uint64_t init_vmcs = (operand == UINT64_C(0x1000)) ? UINT64_C(0x2000) : UINT64_C(0x1000);
            if (!ops.vmcs_init(ops.vmcs_ctx, operand, init_vmcs, ops.phys_addr_bits())) {
                regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
                regs.rip += ex.insn_len;
                (void)vc.hw()->set_regs(regs);
                return exit_act::cont;
            }
            initialized = true;
        }
        if ((op == nested_vmx_op::vmclear || op == nested_vmx_op::vmptrld) && initialized &&
            ops.vmcs_can_bind_cleared(ops.vmcs_ctx, operand)) {
            (void)ops.vmcs_bind_cleared(ops.vmcs_ctx, operand);
        }
        if (op == nested_vmx_op::invept || op == nested_vmx_op::invvpid) {
            bool valid = false;
            if (op == nested_vmx_op::invept) {
                if (ex.insn_info != 0u) {
                    const uint64_t invept_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !ops.guest_gpa_rw(gpa, desc, sizeof(desc), false))
                        return exit_act::fault;
                    const int ist = ops.invept_check_allcontexts(
                        invept_type, desc[0], desc[1], ops.phys_addr_bits());
                    if (ist == 2)
                        return exit_act::fault;
                    valid = (ist == 0);
                } else {
                    if (regs.rcx != 1u && regs.rcx != 2u)
                        return exit_act::fault;
                    valid = true;
                }
                if (valid && vc.hw()->invalidate_nested_ept() != hv_status::ok)
                    return exit_act::fault;
            } else {
                if (ex.insn_info != 0u) {
                    const uint64_t invvpid_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    if (invvpid_type > 3u)
                        return exit_act::fault;
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !ops.guest_gpa_rw(gpa, desc, sizeof(desc), false))
                        return exit_act::fault;
                    const uint64_t vpid = desc[0];
                    const uint64_t linear = desc[1];
                    const bool canonical = (linear + (UINT64_C(1) << 47)) < (UINT64_C(1) << 48);
                    valid = ((vpid >> 16) == 0u) && (invvpid_type == 2u || vpid != 0u) &&
                            (invvpid_type != 0u || canonical);
                } else {
                    if (regs.rcx > 3u)
                        return exit_act::fault;
                    valid = true;
                }
            }
            uint64_t out_flags = regs.rflags;
            bool out_ud = false;
            (void)ops.vmcs_invept_result(ops.vmcs_ctx, valid, regs.rflags, out_flags, out_ud);
            if (out_ud) {
                hv_event ev{};
                ev.type = event_type::hw_exception;
                ev.vector = 6u;
                (void)vc.hw()->inject_event(ev);
                return exit_act::cont;
            }
            regs.rflags = out_flags;
            regs.rip += ex.insn_len;
            (void)vc.hw()->set_regs(regs);
            return exit_act::cont;
        }
        const uint64_t req_field = (ex.insn_info != 0u &&
                                    (op == nested_vmx_op::vmread || op == nested_vmx_op::vmwrite))
                                       ? gpr_by_index(regs, vmwrite_field_reg)
                                       : regs.rdx;
        const uint64_t req_value = (op == nested_vmx_op::vmwrite) ? vmwrite_mem_val : regs.rax;
        uint64_t res_value = 0u;
        uint64_t res_flags = regs.rflags;
        const nested_vmx_status exec_st = ops.vmcs_execute(
            ops.vmcs_ctx, op, operand, req_field, req_value, regs.rflags, res_value, res_flags);
        if (exec_st == nested_vmx_status::success && op == nested_vmx_op::vmxoff)
            initialized = false;
        if (exec_st == nested_vmx_status::entry_request) {
            if (!l2_vmcs_allocated) {
                if (!ops.alloc_page || !ops.read_vmcs_revision || !ops.alloc_page(l2_vmcs_hpa, l2_vmcs_va)) {
                    regs.rflags = ops.vmcs_entry_fail(ops.vmcs_ctx, 7u, regs.rflags);
                    regs.rip += ex.insn_len;
                    (void)vc.hw()->set_regs(regs);
                    return exit_act::cont;
                }
                *static_cast<uint32_t *>(l2_vmcs_va) = ops.read_vmcs_revision();
                l2_vmcs_allocated = true;
            }
            const hvcpu::nested_entry_source source{ops.vmcs_ctx, ops.vmcs_peek, ops.vmcs_current_gpa};
            const hvcpu::nested_entry_clock clock{timer_enabled, timer_deadline, ops.vmx_timer, ops.extended_profile,
                                                 ops.timer_shift, ops.read_tsc, ops.preempt_ticks};
            if (vc.hw()->prepare_nested_entry(l2_vmcs_hpa, regs, l1_sregs, source, clock) == hv_status::ok) {
                entry_pending = true;
                entry_saved_rflags = regs.rflags;
                entry_insn_len = ex.insn_len;
                return exit_act::cont;
            }
            timer_enabled = false;
            timer_deadline = 0u;
            regs.rflags = ops.vmcs_entry_fail(ops.vmcs_ctx, 7u, regs.rflags);
            regs.rip += ex.insn_len;
            (void)vc.hw()->set_regs(regs);
            return exit_act::cont;
        }
        if (exec_st == nested_vmx_status::fault_ud || exec_st == nested_vmx_status::fault_gp) {
            hv_event ev{};
            ev.type = event_type::hw_exception;
            ev.vector = (exec_st == nested_vmx_status::fault_ud) ? 6u : 13u;
            ev.has_error_code = (exec_st == nested_vmx_status::fault_gp);
            ev.error_code = 0u;
            (void)vc.hw()->inject_event(ev);
            return exit_act::cont;
        }
        if (exec_st == nested_vmx_status::success && op == nested_vmx_op::invept)
            (void)vc.hw()->invalidate_nested_ept();
        if (exec_st == nested_vmx_status::success && op == nested_vmx_op::vmptrst && vmptrst_to_mem) {
            if (!ops.guest_gpa_rw(vmptrst_mem_gpa, &res_value, 8u, true))
                return exit_act::fault;
        }
        if (exec_st == nested_vmx_status::success && op == nested_vmx_op::vmread) {
            if (ex.insn_info != 0u) {
                if (vmread_to_mem) {
                    if (!ops.guest_gpa_rw(vmread_mem_gpa, &res_value, 8u, true))
                        return exit_act::fault;
                } else {
                    set_gpr_by_index(regs, vmread_reg_dst, res_value);
                }
            } else {
                regs.rax = res_value;
            }
        }
        regs.rflags = res_flags;
        regs.rip += ex.insn_len;
        (void)vc.hw()->set_regs(regs);
        return exit_act::cont;
    }

    void nested_vcpu_orchestrator::recover_entry_fault(vcpu *vc, const hv_exit &ex, exit_act &act) noexcept {
        if (act != exit_act::fault || !entry_pending || !ops.vmcs_ctx)
            return;
        const bool vmentry_rejected = (ex.valid_fields & kHvExitValidVmentryRejected) != 0u;
        if (vc && vc->hw()) {
            if (vmentry_rejected) {
                uint64_t fail_flags = entry_saved_rflags;
                if (vc->hw()->drain_nested_l2() == hv_status::ok &&
                    ops.vmcs_entry_fail_status(ops.vmcs_ctx, 7u, entry_saved_rflags, fail_flags)) {
                    hv_gprs l1_regs{};
                    if (vc->hw()->get_regs(l1_regs) == hv_status::ok) {
                        l1_regs.rflags = fail_flags;
                        l1_regs.rip += entry_insn_len;
                        if (vc->hw()->set_regs(l1_regs) == hv_status::ok)
                            act = exit_act::cont;
                    }
                } else {
                    (void)ops.vmcs_entry_cancel(ops.vmcs_ctx);
                }
            } else {
                (void)vc->hw()->drain_nested_l2();
                (void)ops.vmcs_entry_cancel(ops.vmcs_ctx);
            }
        } else {
            (void)ops.vmcs_entry_cancel(ops.vmcs_ctx);
        }
        entry_pending = false;
    }

    void nested_vcpu_orchestrator::on_quiesce(bool drained_l2) noexcept {
        if (!ops.vmcs_ctx)
            return;
        if (drained_l2 && ops.vmcs_running && ops.vmcs_running(ops.vmcs_ctx))
            (void)ops.vmcs_return_from_l2(ops.vmcs_ctx);
        if (entry_pending) {
            (void)ops.vmcs_entry_cancel(ops.vmcs_ctx);
            entry_pending = false;
        }
    }

    bool nested_vcpu_orchestrator::clear_l2_vmcs(hvcpu &hw) const noexcept {
        if (!l2_vmcs_allocated || l2_vmcs_hpa == 0u)
            return true;
        return hw.clear_nested_l2_vmcs(l2_vmcs_hpa) == hv_status::ok;
    }

    bool nested_vcpu_orchestrator::release_l2_vmcs() noexcept {
        if (l2_vmcs_allocated && l2_vmcs_hpa != 0u) {
            if (ops.try_free_page && ops.try_free_page(l2_vmcs_hpa, l2_vmcs_va)) {
                *this = {};
                return true;
            }
            return false;
        }
        initialized = false;
        return true;
    }

}  // namespace syle
