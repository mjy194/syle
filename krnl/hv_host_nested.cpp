#include "hv_host_runtime.hpp"

#if defined(SYLE_KERNEL) && defined(SYLE_NESTED_VMX)
#include "../hvpp/hv/vmx/vmx_backend.hpp"
#include "../hvpp/vm/nested/orchestrator.hpp"

namespace syle::mach::detail_rt {

    namespace {

#ifdef SYLE_NESTED_EXTENDED_PROFILE
        constexpr bool kNestedExtendedProfile = true;
#else
        constexpr bool kNestedExtendedProfile = false;
#endif
#ifdef SYLE_NESTED_VMX_TIMER
        constexpr bool kNestedVmxTimer = true;
#else
        constexpr bool kNestedVmxTimer = false;
#endif

        constinit vmx::backend::nested_vmcs_storage g_nested_vmcs[kMaxRuntimeVcpus]{};
        constinit nested_vcpu_orchestrator g_nested_orch[kMaxRuntimeVcpus]{};

        vmx::backend::nested_vmcs_storage &as_vmcs(void *ctx) noexcept {
            return *static_cast<vmx::backend::nested_vmcs_storage *>(ctx);
        }

        const vmx::backend::nested_vmcs_storage &as_const_vmcs(const void *ctx) noexcept {
            return *static_cast<const vmx::backend::nested_vmcs_storage *>(ctx);
        }

        vmx::backend::nested_op to_backend_op(nested_vmx_op op) noexcept {
            using b_op = vmx::backend::nested_op;
            switch (op) {
                case nested_vmx_op::vmxon: return b_op::vmxon;
                case nested_vmx_op::vmxoff: return b_op::vmxoff;
                case nested_vmx_op::vmclear: return b_op::vmclear;
                case nested_vmx_op::vmptrld: return b_op::vmptrld;
                case nested_vmx_op::vmptrst: return b_op::vmptrst;
                case nested_vmx_op::vmread: return b_op::vmread;
                case nested_vmx_op::vmwrite: return b_op::vmwrite;
                case nested_vmx_op::vmlaunch: return b_op::vmlaunch;
                case nested_vmx_op::vmresume: return b_op::vmresume;
                case nested_vmx_op::invept: return b_op::invept;
                case nested_vmx_op::invvpid: return b_op::invvpid;
            }
            return b_op::vmxon;
        }

        nested_vmx_status from_backend_status(vmx::backend::nested_exec_status st) noexcept {
            using b_st = vmx::backend::nested_exec_status;
            switch (st) {
                case b_st::success: return nested_vmx_status::success;
                case b_st::entry_request: return nested_vmx_status::entry_request;
                case b_st::fault_ud: return nested_vmx_status::fault_ud;
                case b_st::fault_gp: return nested_vmx_status::fault_gp;
                default: return nested_vmx_status::other;
            }
        }

        uint32_t read_hw_vmcs_revision() noexcept {
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x480u));
            return lo & 0x7fffffffu;
        }

        bool host_alloc_page(uint64_t &out_hpa, void *&out_va) noexcept {
            return krnl_host_alloc_page(nullptr, out_hpa, out_va);
        }

        bool host_try_free_page(uint64_t hpa, void *va) noexcept {
            return krnl_host_try_free_page(nullptr, hpa, va);
        }

        bool cb_vmcs_peek(const void *vmcs, uint32_t field, uint64_t &out_val) noexcept {
            return vmx::backend::nested_vmcs_peek(as_const_vmcs(vmcs), field, out_val);
        }

        bool cb_vmcs_exit_store(void *vmcs, uint32_t field, uint64_t val) noexcept {
            return vmx::backend::nested_vmcs_exit_store(as_vmcs(vmcs), field, val);
        }

        bool cb_vmcs_has_root(const void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_has_root(as_const_vmcs(vmcs));
        }

        bool cb_vmcs_init(void *vmcs, uint64_t vmxon_pa, uint64_t init_vmcs_pa, unsigned phys_bits) noexcept {
            return vmx::backend::nested_vmcs_init(as_vmcs(vmcs), vmxon_pa, init_vmcs_pa, phys_bits);
        }

        bool cb_vmcs_can_bind_cleared(const void *vmcs, uint64_t gpa) noexcept {
            return vmx::backend::nested_vmcs_can_bind_cleared(as_const_vmcs(vmcs), gpa);
        }

        bool cb_vmcs_bind_cleared(void *vmcs, uint64_t gpa) noexcept {
            return vmx::backend::nested_vmcs_bind_cleared(as_vmcs(vmcs), gpa);
        }

        bool cb_vmcs_running(const void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_running(as_const_vmcs(vmcs));
        }

        uint64_t cb_vmcs_current_gpa(const void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_current_gpa(as_const_vmcs(vmcs));
        }

        nested_vmx_status cb_vmcs_execute(void *vmcs, nested_vmx_op op, uint64_t operand, uint64_t field,
                                          uint64_t value, uint64_t in_rflags, uint64_t &out_value,
                                          uint64_t &out_rflags) noexcept {
            return from_backend_status(vmx::backend::nested_vmcs_execute(
                as_vmcs(vmcs), to_backend_op(op), operand, field, value, in_rflags, out_value, out_rflags));
        }

        uint64_t cb_vmcs_entry_fail(void *vmcs, uint32_t err, uint64_t in_rflags) noexcept {
            return vmx::backend::nested_vmcs_entry_fail(as_vmcs(vmcs), err, in_rflags);
        }

        bool cb_vmcs_entry_fail_status(void *vmcs, uint32_t err, uint64_t in_rflags, uint64_t &out_rflags) noexcept {
            return vmx::backend::nested_vmcs_entry_fail_status(as_vmcs(vmcs), err, in_rflags, out_rflags);
        }

        bool cb_vmcs_entry_commit(void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_entry_commit(as_vmcs(vmcs));
        }

        bool cb_vmcs_entry_cancel(void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_entry_cancel(as_vmcs(vmcs));
        }

        bool cb_vmcs_failed_entry_finish(void *vmcs, uint32_t raw_reason, uint64_t qual) noexcept {
            return vmx::backend::nested_vmcs_failed_entry_finish(as_vmcs(vmcs), raw_reason, qual);
        }

        bool cb_vmcs_failed_entry_reflect(void *vmcs, uint32_t raw_reason, uint64_t qual) noexcept {
            return vmx::backend::nested_vmcs_failed_entry_reflect(as_vmcs(vmcs), raw_reason, qual);
        }

        bool cb_vmcs_return_from_l2(void *vmcs) noexcept {
            return vmx::backend::nested_vmcs_return_from_l2(as_vmcs(vmcs));
        }

        bool cb_vmcs_invept_result(void *vmcs, bool valid, uint64_t in_rflags, uint64_t &out_rflags,
                                   bool &out_ud) noexcept {
            return vmx::backend::nested_vmcs_invept_result(as_vmcs(vmcs), valid, in_rflags, out_rflags, out_ud);
        }

        int cb_invept_check_allcontexts(uint64_t type, uint64_t eptp, uint64_t rsvd, unsigned phys_bits) noexcept {
            return vmx::backend::nested_invept_check_allcontexts(type, eptp, rsvd, phys_bits);
        }

        nested_backend_ops make_nested_ops(uint32_t vcpu_id) noexcept {
            nested_backend_ops ops{};
            ops.vmcs_ctx = &g_nested_vmcs[vcpu_id];
            ops.extended_profile = kNestedExtendedProfile;
            ops.vmx_timer = kNestedVmxTimer;
            ops.timer_shift = vmx::backend::kDefaultNestedTimerShift;
            ops.capability_msr = vmx::backend::nested_capability_msr;
            ops.vmcs_peek = cb_vmcs_peek;
            ops.vmcs_exit_store = cb_vmcs_exit_store;
            ops.vmcs_has_root = cb_vmcs_has_root;
            ops.vmcs_init = cb_vmcs_init;
            ops.vmcs_can_bind_cleared = cb_vmcs_can_bind_cleared;
            ops.vmcs_bind_cleared = cb_vmcs_bind_cleared;
            ops.vmcs_running = cb_vmcs_running;
            ops.vmcs_current_gpa = cb_vmcs_current_gpa;
            ops.vmcs_execute = cb_vmcs_execute;
            ops.vmcs_entry_fail = cb_vmcs_entry_fail;
            ops.vmcs_entry_fail_status = cb_vmcs_entry_fail_status;
            ops.vmcs_entry_commit = cb_vmcs_entry_commit;
            ops.vmcs_entry_cancel = cb_vmcs_entry_cancel;
            ops.vmcs_failed_entry_finish = cb_vmcs_failed_entry_finish;
            ops.vmcs_failed_entry_reflect = cb_vmcs_failed_entry_reflect;
            ops.vmcs_return_from_l2 = cb_vmcs_return_from_l2;
            ops.vmcs_invept_result = cb_vmcs_invept_result;
            ops.invept_check_allcontexts = cb_invept_check_allcontexts;
            ops.preempt_ticks = vmx::backend::nested_preempt_ticks;
            ops.alloc_page = host_alloc_page;
            ops.try_free_page = host_try_free_page;
            ops.read_vmcs_revision = read_hw_vmcs_revision;
            ops.read_tsc = read_tsc;
            ops.phys_addr_bits = detect_phys_addr_bits;
            ops.guest_gpa_rw = krnl_guest_gpa_rw;
            ops.gva_to_gpa = krnl_gva_to_gpa;
            return ops;
        }

    }  // namespace

    bool krnl_nested_read_msr(void *ctx, uint32_t msr, uint64_t &val) noexcept {
        const auto *orch = static_cast<const nested_vcpu_orchestrator *>(ctx);
        return orch && orch->read_msr(msr, val);
    }

    exit_act krnl_nested_handle_exit(void *ctx, vcpu &vc, const hv_exit &ex) noexcept {
        auto *orch = static_cast<nested_vcpu_orchestrator *>(ctx);
        return orch ? orch->handle_exit(vc, ex) : exit_act::fault;
    }

    void krnl_nested_recover_entry_fault(uint32_t vcpu_id, const hv_exit &exit, exit_act &act) noexcept {
        if (!g_vmm || act != exit_act::fault || vcpu_id >= kMaxRuntimeVcpus)
            return;
        g_nested_orch[vcpu_id].recover_entry_fault(g_vmm->cpu(vcpu_id), exit, act);
    }

    bool krnl_nested_clear_vcpu_l2_vmcs(uint32_t vcpu_id, hvcpu &hw) noexcept {
        if (vcpu_id >= kMaxRuntimeVcpus)
            return true;
        return g_nested_orch[vcpu_id].clear_l2_vmcs(hw);
    }

    bool krnl_nested_release_all_l2_vmcs() noexcept {
        bool ok = true;
        for (uint32_t i = 0; i < kMaxRuntimeVcpus; ++i) {
            if (g_nested_orch[i].release_l2_vmcs()) {
                g_nested_vmcs[i] = {};
            } else {
                ok = false;
            }
        }
        return ok;
    }

    void krnl_nested_bind_vcpu(uint32_t vcpu_id, vcpu &vc) noexcept {
        if (vcpu_id >= kMaxRuntimeVcpus)
            return;
        g_nested_vmcs[vcpu_id] = {};
        g_nested_orch[vcpu_id].bind(make_nested_ops(vcpu_id));
        vc.bind_nested_sink({&g_nested_orch[vcpu_id], krnl_nested_handle_exit, krnl_nested_read_msr});
    }

    void krnl_nested_on_quiesce_vcpu(uint32_t vcpu_id, bool drained_l2) noexcept {
        if (vcpu_id >= kMaxRuntimeVcpus)
            return;
        g_nested_orch[vcpu_id].on_quiesce(drained_l2);
    }

}  // namespace syle::mach::detail_rt
#endif
