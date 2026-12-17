#include "vmx_backend.hpp"
#include "hw/locking.hpp"
#include "nested/l2_config.hpp"
#include "nested/nested_vmx.h"

namespace syle::vmx {

    namespace {
        constinit spin_lock g_vmcs12_lock{};
    }  // namespace

    struct nested::logical_slot {
            nvmx state{};
            turn_state turn{};
            const nested *owner{};
    };
    constinit nested::logical_slot nested::_vmcs12_slots[hvm::kMaxCpus]{};

    bool nested::attach_vmcs12(const platform *services) noexcept {
        if (services && (!services->acquire_vmcs02 || !services->phys_addr_bits ||
                         !services->guest_gpa_rw || !services->gva_to_gpa ||
                         (services->timer && !services->read_tsc)))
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

    void nested::release_vmcs12() noexcept {
        if (!_l1)
            return;
        spin_guard lock(g_vmcs12_lock);
        _l1->state = {};
        _l1->turn = {};
        _l1->owner = nullptr;
        _l1 = nullptr;
    }

    nvmx *nested::logical() noexcept { return _l1 ? &_l1->state : nullptr; }
    const nvmx *nested::logical() const noexcept { return _l1 ? &_l1->state : nullptr; }

    void *backend::attach_nested(hvcpu &hw, const nested::platform *services) noexcept {
        // Only the kernel's trusted assembly calls this, with the typed
        // hvcpu obtained from the VMX factory, before any Guest entry.
        if (!hw.has_typed_backend() || hw.backend_vendor() != vendor)
            return nullptr;
        auto &n = static_cast<detail::hvcpu_impl<backend> &>(hw).state().nested_state();
        return n.attach_vmcs12(services) ? &n : nullptr;
    }

    namespace {
        bool map_vmx_exit_to_op(uint32_t raw_reason, nested::logical_op &out_op) noexcept {
            switch (raw_reason) {
                case 19u: out_op = nested::logical_op::vmclear; return true;
                case 20u: out_op = nested::logical_op::vmlaunch; return true;
                case 21u: out_op = nested::logical_op::vmptrld; return true;
                case 22u: out_op = nested::logical_op::vmptrst; return true;
                case 23u: out_op = nested::logical_op::vmread; return true;
                case 24u: out_op = nested::logical_op::vmresume; return true;
                case 25u: out_op = nested::logical_op::vmwrite; return true;
                case 26u: out_op = nested::logical_op::vmxoff; return true;
                case 27u: out_op = nested::logical_op::vmxon; return true;
                case 50u: out_op = nested::logical_op::invept; return true;
                case 53u: out_op = nested::logical_op::invvpid; return true;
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

    bool nested::confirm_hardware_entry() noexcept {
        _launched = true;
        if (!_l1 || !_l1->turn.entry_pending)
            return true;
        if (!vmcs_entry_commit())
            return false;
        _l1->turn.entry_pending = false;
        return true;
    }

    hv_status nested::consume_exit(vcpu &cpu, hv_exit &ex) noexcept {
        if (!_l1 || !_l1->turn.configured || ex.reason == exit_reason::none ||
            (!_active && ex.reason != exit_reason::nested))
            return hv_status::ok;
        auto &turn = _l1->turn;
        const auto result = _active ? handle_l2_exit(cpu, turn, ex) : handle_l1_instruction(cpu, turn, ex);
        if (result == hv_status::ok) {
            // Already consumed on the bound core. No MMIO/PIO/ticket may
            // escape into VM, even when the original L2 exit was I/O.
            ex = {};
            ex.reason = exit_reason::none;
        }
        return result;
    }

    hv_status nested::handle_l2_exit(vcpu &cpu, turn_state &turn, const hv_exit &ex) noexcept {
        const auto finish_l2 = [&]() noexcept {
            return reflect_l2(cpu, ex, this,
                backend::nested_vmcs_peek, backend::nested_vmcs_exit_store,
                backend::nested_vmcs_current_gpa, backend::nested_vmcs_return_from_l2);
        };
        if ((ex.raw_reason & UINT32_C(0x80000000)) != 0u) {
            turn.timer_armed = false;
            if (turn.entry_pending) {
                if (!vmcs_failed_entry_finish(ex.raw_reason, ex.qual) &&
                    !vmcs_failed_entry_reflect(ex.raw_reason, ex.qual))
                    (void)vmcs_entry_cancel();
                turn.entry_pending = false;
            }
            return finish_l2();
        }
        if (turn.timer_armed) {
            if (ex.raw_reason == 52u && turn.ops.read_tsc) {
                const uint64_t now_tsc = turn.ops.read_tsc();
                if (now_tsc < turn.timer_deadline) {
                    const uint64_t ticks = timer_ticks(turn.ops.extended, turn.timer_deadline, now_tsc,
                                                        backend::kDefaultNestedTimerShift);
                    hv_gprs gprs{};
                    hv_sregs sregs{};
                    uint32_t activity = 0;
                    uint32_t intr = 0;
                    if (get_l2(cpu, gprs, sregs, &activity, &intr) == hv_status::ok &&
                        resume_timer_slice(cpu, turn.vmcs02_grant, gprs, sregs, activity, intr, ticks) ==
                            hv_status::ok)
                        return hv_status::ok;
                    turn.timer_armed = false;
                    return hv_status::hw_fault;
                }
            }
            turn.timer_armed = false;
        }
        return finish_l2();
    }

    hv_status nested::handle_l1_instruction(vcpu &cpu, turn_state &turn, const hv_exit &ex) noexcept {
        /* L1 VMX instruction handling & L2 entry orchestration */
        hv_gprs regs{};
        if (cpu.get_regs(regs) != hv_status::ok)
            return hv_status::hw_fault;
        logical_op op = logical_op::vmxon;
        if (!map_vmx_exit_to_op(ex.raw_reason, op)) {
            regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
            regs.rip += ex.insn_len;
            (void)cpu.set_regs(regs);
            return hv_status::ok;
        }
        hv_sregs l1_sregs{};
        (void)cpu.get_sregs(l1_sregs);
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
        if (ex.insn_info == 0u &&
            (op == logical_op::vmread || op == logical_op::vmwrite || op == logical_op::vmptrst))
            return hv_status::hw_fault;
        if (ex.insn_info != 0u) {
            if (op == logical_op::vmread || op == logical_op::vmwrite) {
                vmwrite_field_reg = (ex.insn_info >> 28) & 15u;
                vmread_reg_dst = (ex.insn_info >> 3) & 15u;
                if ((ex.insn_info & (UINT32_C(1) << 10)) == 0u) {
                    uint64_t ea = 0u, gpa = 0u;
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                        return hv_status::hw_fault;
                    if (op == logical_op::vmwrite) {
                        if (!turn.ops.guest_gpa_rw(gpa, &vmwrite_mem_val, 8u, false))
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
                    !turn.ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa))
                    return hv_status::hw_fault;
                vmptrst_to_mem = true;
                vmptrst_mem_gpa = gpa;
            } else if (op == logical_op::vmxon || op == logical_op::vmptrld || op == logical_op::vmclear) {
                uint64_t ea = 0u, gpa = 0u;
                uint64_t mem_op = 0u;
                if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                    !turn.ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                    !turn.ops.guest_gpa_rw(gpa, &mem_op, 8u, false))
                    return hv_status::hw_fault;
                operand = mem_op;
            }
        }
        if (op == logical_op::vmxon && (!turn.initialized || !vmcs_has_root())) {
            const uint64_t init_vmcs = (operand == UINT64_C(0x1000)) ? UINT64_C(0x2000) : UINT64_C(0x1000);
            if (!vmcs_init(operand, init_vmcs, turn.ops.phys_addr_bits())) {
                regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1);
                regs.rip += ex.insn_len;
                (void)cpu.set_regs(regs);
                return hv_status::ok;
            }
            turn.initialized = true;
        }
        if ((op == logical_op::vmclear || op == logical_op::vmptrld) && turn.initialized &&
            vmcs_can_bind_cleared(operand)) {
            (void)vmcs_bind_cleared(operand);
        }
        if (op == logical_op::invept || op == logical_op::invvpid) {
            bool valid = false;
            if (op == logical_op::invept) {
                if (ex.insn_info != 0u) {
                    const uint64_t invept_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !turn.ops.guest_gpa_rw(gpa, desc, sizeof(desc), false))
                        return hv_status::hw_fault;
                    const int ist = nested_local_invept_check_allcontexts(
                        invept_type, desc[0], desc[1], turn.ops.phys_addr_bits());
                    if (ist == NESTED_LOCAL_INVEPT_UNSUPPORTED)
                        return hv_status::hw_fault;
                    valid = (ist == NESTED_LOCAL_INVEPT_OK);
                } else {
                    if (regs.rcx != 1u && regs.rcx != 2u)
                        return hv_status::hw_fault;
                    valid = true;
                }
                if (valid && invalidate_ept02(cpu) != hv_status::ok)
                    return hv_status::hw_fault;
            } else {
                if (ex.insn_info != 0u) {
                    const uint64_t invvpid_type = gpr_by_index(regs, (ex.insn_info >> 28) & 15u);
                    if (invvpid_type > 3u)
                        return hv_status::hw_fault;
                    uint64_t ea = 0u, gpa = 0u;
                    uint64_t desc[2]{};
                    if (!decode_vmx_mem_ea(ex.insn_info, ex.qual, regs, ea) ||
                        !turn.ops.gva_to_gpa(l1_sregs.cr0, l1_sregs.cr3, ea, gpa) ||
                        !turn.ops.guest_gpa_rw(gpa, desc, sizeof(desc), false))
                        return hv_status::hw_fault;
                    const uint64_t vpid = desc[0];
                    const uint64_t linear = desc[1];
                    const bool canonical = (linear + (UINT64_C(1) << 47)) < (UINT64_C(1) << 48);
                    valid = ((vpid >> 16) == 0u) && (invvpid_type == 2u || vpid != 0u) &&
                            (invvpid_type != 0u || canonical);
                } else {
                    if (regs.rcx > 3u)
                        return hv_status::hw_fault;
                    valid = true;
                }
            }
            uint64_t out_flags = regs.rflags;
            bool out_ud = false;
            (void)vmcs_invept_result(valid, regs.rflags, out_flags, out_ud);
            if (out_ud) {
                hv_event ev{};
                ev.type = event_type::hw_exception;
                ev.vector = 6u;
                (void)cpu.inject_event(ev);
                return hv_status::ok;
            }
            regs.rflags = out_flags;
            regs.rip += ex.insn_len;
            (void)cpu.set_regs(regs);
            return hv_status::ok;
        }
        const uint64_t req_field = (ex.insn_info != 0u &&
                                    (op == logical_op::vmread || op == logical_op::vmwrite))
                                       ? gpr_by_index(regs, vmwrite_field_reg)
                                       : regs.rdx;
        const uint64_t req_value = (op == logical_op::vmwrite) ? vmwrite_mem_val : regs.rax;
        uint64_t res_value = 0u;
        uint64_t res_flags = regs.rflags;
        const logical_status exec_st = vmcs_execute(
            op, operand, req_field, req_value, regs.rflags, res_value, res_flags);
        if (exec_st == logical_status::success && op == logical_op::vmxoff)
            turn.initialized = false;
        if (exec_st == logical_status::entry_request) {
            if (!turn.vmcs02_grant) {
                uint64_t hpa = 0;
                void *va = nullptr;
                auto *core = pcpu::registered(cpu.pcpu_id);
                // The revision is the one validated for this physical core's
                // live VMXON session. VM never writes a VMCS revision id.
                if (!core || !core->transport.session || !core->transport.session->cpu.active ||
                    !turn.ops.acquire_vmcs02(turn.ops.vmcs02_context, hpa, va) ||
                    !va || !hpa || (hpa & 4095u) != 0u) {
                    regs.rflags = vmcs_entry_fail(7u, regs.rflags);
                    regs.rip += ex.insn_len;
                    (void)cpu.set_regs(regs);
                    return hv_status::ok;
                }
                *static_cast<uint32_t *>(va) =
                    static_cast<uint32_t>(core->transport.session->basic & UINT64_C(0x7fffffff));
                turn.vmcs02_grant = hpa;
            }
            if (prepare_entry(cpu, turn, regs, l1_sregs) == hv_status::ok) {
                turn.entry_pending = true;
                turn.saved_rflags = regs.rflags;
                turn.entry_insn_len = ex.insn_len;
                return hv_status::ok;
            }
            turn.timer_armed = false;
            turn.timer_deadline = 0u;
            regs.rflags = vmcs_entry_fail(7u, regs.rflags);
            regs.rip += ex.insn_len;
            (void)cpu.set_regs(regs);
            return hv_status::ok;
        }
        if (exec_st == logical_status::fault_ud || exec_st == logical_status::fault_gp) {
            hv_event ev{};
            ev.type = event_type::hw_exception;
            ev.vector = (exec_st == logical_status::fault_ud) ? 6u : 13u;
            ev.has_error_code = (exec_st == logical_status::fault_gp);
            ev.error_code = 0u;
            (void)cpu.inject_event(ev);
            return hv_status::ok;
        }
        if (exec_st == logical_status::success && op == logical_op::invept)
            (void)invalidate_ept02(cpu);
        if (exec_st == logical_status::success && op == logical_op::vmptrst && vmptrst_to_mem) {
            if (!turn.ops.guest_gpa_rw(vmptrst_mem_gpa, &res_value, 8u, true))
                return hv_status::hw_fault;
        }
        if (exec_st == logical_status::success && op == logical_op::vmread) {
            if (ex.insn_info != 0u) {
                if (vmread_to_mem) {
                    if (!turn.ops.guest_gpa_rw(vmread_mem_gpa, &res_value, 8u, true))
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
        (void)cpu.set_regs(regs);
        return hv_status::ok;
    }

    bool nested::recover_entry_fault(hvcpu *hw, const hv_exit &ex) noexcept {
        if (!_l1 || !_l1->turn.entry_pending)
            return false;
        // This hook still runs synchronously on the BSP/AP that completed
        // STEP, after the generic transition returns. It must not retry
        // or advance a turn whose native entry is not known-rejected.
        auto &turn = _l1->turn;
        bool recovered = false;
        if (hw) {
            if ((ex.valid_fields & kHvExitValidVmentryRejected) != 0u) {
                uint64_t fail_flags = turn.saved_rflags;
                if (hw->drain_nested_l2() == hv_status::ok &&
                    vmcs_entry_fail_status(7u, turn.saved_rflags, fail_flags)) {
                    hv_gprs l1_regs{};
                    if (hw->get_regs(l1_regs) == hv_status::ok) {
                        l1_regs.rflags = fail_flags;
                        l1_regs.rip += turn.entry_insn_len;
                        recovered = hw->set_regs(l1_regs) == hv_status::ok;
                    }
                } else {
                    (void)vmcs_entry_cancel();
                }
            } else {
                (void)hw->drain_nested_l2();
                (void)vmcs_entry_cancel();
            }
        } else {
            (void)vmcs_entry_cancel();
        }
        turn.entry_pending = false;
        return recovered;
    }

    void nested::on_quiesce(bool drained_l2) noexcept {
        if (!_l1)
            return;
        if (drained_l2 && vmcs_running())
            (void)vmcs_return_from_l2();
        if (_l1->turn.entry_pending) {
            (void)vmcs_entry_cancel();
            _l1->turn.entry_pending = false;
        }
    }

    bool backend::recover_nested_entry(void *ctx, hvcpu *hw, const hv_exit &ex) noexcept {
        auto *n = static_cast<nested *>(ctx);
        return n && n->recover_entry_fault(hw, ex);
    }

    void backend::quiesce_nested(void *ctx, bool drained_l2) noexcept {
        if (auto *n = static_cast<nested *>(ctx))
            n->on_quiesce(drained_l2);
    }

    void nested::read_l2_controls(hv_nested_l2_config &cfg) const noexcept {
        uint64_t val = 0u;
        if (vmcs_peek(0x4000u, val)) {
            cfg.pin_controls = static_cast<uint32_t>(val);
            cfg.has_controls = true;
        }
        if (vmcs_peek(0x4002u, val)) {
            cfg.proc_controls = static_cast<uint32_t>(val);
            cfg.has_controls = true;
        }
        if (vmcs_peek(0x401eu, val)) {
            cfg.proc_controls2 = static_cast<uint32_t>(val);
            cfg.has_controls = true;
        }
        if (vmcs_peek(0x400cu, val)) {
            cfg.exit_controls = static_cast<uint32_t>(val);
            cfg.has_controls = true;
        }
        if (vmcs_peek(0x4012u, val)) {
            cfg.entry_controls = static_cast<uint32_t>(val);
            cfg.has_controls = true;
        }
        if (vmcs_peek(0x4004u, val))
            cfg.exception_bitmap = static_cast<uint32_t>(val);
        if (vmcs_peek(0x6000u, val))
            cfg.cr0_mask = val;
        if (vmcs_peek(0x6002u, val))
            cfg.cr4_mask = val;
        if (vmcs_peek(0x6004u, val))
            cfg.cr0_read_shadow = val;
        else
            cfg.cr0_read_shadow = cfg.sregs.cr0;
        if (vmcs_peek(0x6006u, val))
            cfg.cr4_read_shadow = val;
        else
            cfg.cr4_read_shadow = cfg.sregs.cr4;
        if (vmcs_peek(0x201au, val) && val != 0u) {
            cfg.eptp = val;
            cfg.has_eptp = true;
        }
    }

    hv_status nested::prepare_entry(vcpu &cpu, turn_state &turn, const hv_gprs &gprs,
                                    const hv_sregs &sregs) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        uint64_t val = 0u;
        if (vmcs_peek(0x681eu, val)) cfg.gprs.rip = val;
        if (vmcs_peek(0x681cu, val)) cfg.gprs.rsp = val;
        if (vmcs_peek(0x6820u, val) && val != 0u) cfg.gprs.rflags = val | 0x2u;
        if (vmcs_peek(0x6800u, val) && val != 0u) cfg.sregs.cr0 = val;
        if (vmcs_peek(0x6802u, val) && val != 0u) cfg.sregs.cr3 = val;
        if (vmcs_peek(0x6804u, val) && val != 0u) cfg.sregs.cr4 = val;
        if (vmcs_peek(0x2806u, val)) cfg.sregs.efer = val;
        if (vmcs_peek(0x681au, val)) cfg.sregs.dr7 = val;
        if (vmcs_peek(0x482au, val)) cfg.sregs.sysenter_cs = static_cast<uint32_t>(val);
        if (vmcs_peek(0x6824u, val)) cfg.sregs.sysenter_esp = val;
        if (vmcs_peek(0x6826u, val)) cfg.sregs.sysenter_eip = val;
        auto load_seg = [&](hv_seg &seg, uint32_t sel, uint32_t lim, uint32_t ar, uint32_t base) noexcept {
            if (vmcs_peek(sel, val)) seg.selector = static_cast<uint16_t>(val);
            if (vmcs_peek(lim, val)) seg.limit = static_cast<uint32_t>(val);
            if (vmcs_peek(ar, val) && val != 0u) seg.attr = static_cast<uint32_t>(val);
            if (vmcs_peek(base, val)) seg.base = val;
        };
        load_seg(cfg.sregs.es, 0x0800u, 0x4800u, 0x4814u, 0x6806u);
        load_seg(cfg.sregs.cs, 0x0802u, 0x4802u, 0x4816u, 0x6808u);
        load_seg(cfg.sregs.ss, 0x0804u, 0x4804u, 0x4818u, 0x680au);
        load_seg(cfg.sregs.ds, 0x0806u, 0x4806u, 0x481au, 0x680cu);
        load_seg(cfg.sregs.fs, 0x0808u, 0x4808u, 0x481cu, 0x680eu);
        load_seg(cfg.sregs.gs, 0x080au, 0x480au, 0x481eu, 0x6810u);
        load_seg(cfg.sregs.ldtr, 0x080cu, 0x480cu, 0x4820u, 0x6812u);
        load_seg(cfg.sregs.tr, 0x080eu, 0x480eu, 0x4822u, 0x6814u);
        if (vmcs_peek(0x6816u, val)) cfg.sregs.gdt_base = val;
        if (vmcs_peek(0x4810u, val)) cfg.sregs.gdt_limit = static_cast<uint16_t>(val);
        if (vmcs_peek(0x6818u, val)) cfg.sregs.idt_base = val;
        if (vmcs_peek(0x4812u, val)) cfg.sregs.idt_limit = static_cast<uint16_t>(val);
        read_l2_controls(cfg);
        if (vmcs_peek(0x4826u, val)) cfg.activity_state = static_cast<uint32_t>(val);
        if (vmcs_peek(0x4824u, val)) cfg.interruptibility = static_cast<uint32_t>(val);
        if (vmcs_peek(0x4016u, val) && (val & (UINT64_C(1) << 31)) != 0u) {
            cfg.entry_intr_info = static_cast<uint32_t>(val);
            if (vmcs_peek(0x4018u, val)) cfg.entry_err_code = static_cast<uint32_t>(val);
            if (vmcs_peek(0x401au, val)) cfg.entry_insn_len = static_cast<uint32_t>(val);
            cfg.has_entry_intr = true;
        }
        turn.timer_armed = false;
        turn.timer_deadline = 0u;
        if (turn.ops.timer && turn.ops.read_tsc && (cfg.pin_controls & (UINT32_C(1) << 6)) != 0u) {
            uint64_t l1_timer = 0u;
            (void)vmcs_peek(0x482eu, l1_timer);
            const uint64_t now_tsc = turn.ops.read_tsc();
            const uint64_t delta_tsc = (l1_timer & UINT64_C(0xffffffff)) << backend::kDefaultNestedTimerShift;
            turn.timer_armed = true;
            turn.timer_deadline = delta_tsc > UINT64_MAX - now_tsc ? UINT64_MAX : now_tsc + delta_tsc;
            cfg.preempt_timer = static_cast<uint32_t>(timer_ticks(turn.ops.extended, turn.timer_deadline,
                                                                  now_tsc, backend::kDefaultNestedTimerShift));
            cfg.has_preempt_timer = true;
        }
        const uint64_t vmcs12 = vmcs_current_gpa();
        const auto sync = sync_l2_config(cpu, turn.vmcs02_grant, cfg);
        return sync == hv_status::ok ? enter_l2(cpu, vmcs12, turn.vmcs02_grant, false, 0u) : sync;
    }

    hv_status nested::resume_timer_slice(vcpu &cpu, uint64_t vmcs02, const hv_gprs &gprs,
                                         const hv_sregs &sregs, uint32_t activity,
                                         uint32_t interruptibility, uint64_t ticks) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        cfg.activity_state = activity;
        cfg.interruptibility = interruptibility;
        read_l2_controls(cfg);
        cfg.preempt_timer = static_cast<uint32_t>(ticks);
        cfg.has_preempt_timer = true;
        const uint64_t vmcs12 = vmcs_current_gpa();
        const auto drain = drain_l2(cpu);
        if (drain != hv_status::ok)
            return drain;
        const auto sync = sync_l2_config(cpu, vmcs02, cfg);
        return sync == hv_status::ok ? enter_l2(cpu, vmcs12, vmcs02, false, 0u) : sync;
    }

    bool nested::vmcs_init(uint64_t on_region, uint64_t vmcs_region, uint32_t phys_bits) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_init(n, on_region, vmcs_region, phys_bits);
    }

    bool backend::nested_vmcs_init(void *state, uint64_t on_region, uint64_t vmcs_region, uint32_t phys_bits) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_init(on_region, vmcs_region, phys_bits) : false;
    }

    bool nested::vmcs_running() const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->running;
    }

    bool backend::nested_vmcs_running(const void *state) noexcept {
        auto *n = static_cast<const nested *>(state);
        return n ? n->vmcs_running() : false;
    }

    bool nested::vmcs_entry_fail_status(uint32_t error, uint64_t rflags, uint64_t &out_flags) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        const auto fres = nvmx_entry_fail(n, error, rflags);
        out_flags = fres.flags;
        return fres.status == NVMX_FAIL_VALID || fres.status == NVMX_FAIL_INVALID;
    }

    bool backend::nested_vmcs_entry_fail_status(void *state, uint32_t error, uint64_t rflags, uint64_t &out_flags) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_entry_fail_status(error, rflags, out_flags) : false;
    }

    bool nested::vmcs_has_root() const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->root;
    }

    bool backend::nested_vmcs_has_root(const void *state) noexcept {
        auto *n = static_cast<const nested *>(state);
        return n ? n->vmcs_has_root() : false;
    }

    bool nested::vmcs_can_bind_cleared(uint64_t operand) const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return n->root && !n->active && n->current == NVMX_NONE && operand != n->vmcs_region;
    }

    bool backend::nested_vmcs_can_bind_cleared(const void *state, uint64_t operand) noexcept {
        auto *n = static_cast<const nested *>(state);
        return n ? n->vmcs_can_bind_cleared(operand) : false;
    }

    bool nested::vmcs_bind_cleared(uint64_t operand) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_bind_cleared(n, operand, nullptr);
    }

    bool backend::nested_vmcs_bind_cleared(void *state, uint64_t operand) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_bind_cleared(operand) : false;
    }

    uint64_t nested::vmcs_current_gpa() const noexcept {
        const auto *n = logical();
        if (!n)
            return 0u;
        return (n->current != NVMX_NONE) ? n->current : n->vmcs_region;
    }

    uint64_t backend::nested_vmcs_current_gpa(const void *state) noexcept {
        auto *n = static_cast<const nested *>(state);
        return n ? n->vmcs_current_gpa() : 0u;
    }

    bool nested::vmcs_peek(uint32_t field, uint64_t &val) const noexcept {
        const auto *n = logical();
        if (!n)
            return false;
        return nvmx_peek(n, field, &val);
    }

    bool backend::nested_vmcs_peek(const void *state, uint32_t field, uint64_t &val) noexcept {
        auto *n = static_cast<const nested *>(state);
        return n ? n->vmcs_peek(field, val) : false;
    }

    bool nested::vmcs_exit_store(uint32_t field, uint64_t val) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_exit_store(n, field, val);
    }

    bool backend::nested_vmcs_exit_store(void *state, uint32_t field, uint64_t val) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_exit_store(field, val) : false;
    }

    bool nested::vmcs_failed_entry_finish(uint32_t reason, uint64_t qual) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_failed_entry_finish(n, reason, qual);
    }

    bool backend::nested_vmcs_failed_entry_finish(void *state, uint32_t reason, uint64_t qual) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_failed_entry_finish(reason, qual) : false;
    }

    bool nested::vmcs_failed_entry_reflect(uint32_t reason, uint64_t qual) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_failed_entry_reflect(n, reason, qual);
    }

    bool backend::nested_vmcs_failed_entry_reflect(void *state, uint32_t reason, uint64_t qual) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_failed_entry_reflect(reason, qual) : false;
    }

    bool nested::vmcs_entry_cancel() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_entry_cancel(n);
    }

    bool backend::nested_vmcs_entry_cancel(void *state) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_entry_cancel() : false;
    }

    bool nested::vmcs_entry_commit() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_entry_commit(n);
    }

    bool backend::nested_vmcs_entry_commit(void *state) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_entry_commit() : false;
    }

    bool nested::vmcs_return_from_l2() noexcept {
        auto *n = logical();
        if (!n)
            return false;
        return nvmx_return_from_l2(n);
    }

    bool backend::nested_vmcs_return_from_l2(void *state) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_return_from_l2() : false;
    }

    bool nested::vmcs_invept_result(bool valid, uint64_t rflags, uint64_t &out_flags, bool &out_ud) noexcept {
        auto *n = logical();
        if (!n)
            return false;
        const auto res = nvmx_invept_result(n, valid, rflags);
        out_flags = res.flags;
        out_ud = (res.status == NVMX_FAULT_UD);
        return true;
    }

    bool backend::nested_vmcs_invept_result(void *state, bool valid, uint64_t rflags, uint64_t &out_flags, bool &out_ud) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_invept_result(valid, rflags, out_flags, out_ud) : false;
    }

    uint64_t nested::vmcs_entry_fail(uint32_t error, uint64_t rflags) noexcept {
        auto *n = logical();
        if (!n)
            return 0u;
        return nvmx_entry_fail(n, error, rflags).flags;
    }

    uint64_t backend::nested_vmcs_entry_fail(void *state, uint32_t error, uint64_t rflags) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_entry_fail(error, rflags) : 0u;
    }

    nested::logical_status nested::vmcs_execute(logical_op op, uint64_t operand, uint64_t field, uint64_t value, uint64_t flags, uint64_t &out_value, uint64_t &out_flags) noexcept {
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
            case NVMX_SUCCESS: return logical_status::success;
            case NVMX_FAIL_INVALID: return logical_status::fail_invalid;
            case NVMX_FAIL_VALID: return logical_status::fail_valid;
            case NVMX_FAULT_UD: return logical_status::fault_ud;
            case NVMX_FAULT_GP: return logical_status::fault_gp;
            case NVMX_UNSUPPORTED: return logical_status::unsupported;
            case NVMX_ENTRY_REQUEST: return logical_status::entry_request;
            default: return logical_status::unsupported;
        }
    }

    backend::nested_exec_status backend::nested_vmcs_execute(void *state, nested_op op, uint64_t operand, uint64_t field, uint64_t value, uint64_t flags, uint64_t &out_value, uint64_t &out_flags) noexcept {
        auto *n = static_cast<nested *>(state);
        return n ? n->vmcs_execute(op, operand, field, value, flags, out_value, out_flags) : nested_exec_status::unsupported;
    }

    bool nested::runtime_profile(bool &extended, bool &timer) const noexcept {
        if (!_l1 || !_l1->turn.configured)
            return false;
        extended = _l1->turn.ops.extended;
        timer = _l1->turn.ops.timer;
        return true;
    }


}  // namespace syle::vmx
