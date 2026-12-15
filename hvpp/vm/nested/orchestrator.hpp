#ifndef SYLE_VM_NESTED_ORCHESTRATOR_HPP
#define SYLE_VM_NESTED_ORCHESTRATOR_HPP

#include <cstddef>
#include <cstdint>

#include "../vcpu/vcpu.hpp"

namespace syle {

    enum class nested_vmx_op : uint8_t {
        vmxon,
        vmxoff,
        vmclear,
        vmptrld,
        vmptrst,
        vmread,
        vmwrite,
        vmlaunch,
        vmresume,
        invept,
        invvpid,
    };

    enum class nested_vmx_status : uint8_t {
        success,
        entry_request,
        fault_ud,
        fault_gp,
        other,
    };

    struct nested_backend_ops {
        void *vmcs_ctx{};
        bool extended_profile{};
        bool vmx_timer{};
        uint32_t timer_shift{5u};

        /* Vendor VMCS/VMX hardware primitives (injected from hv/vmx adapter). */
        bool (*capability_msr)(uint32_t msr, bool extended, bool timer, uint64_t &out_val) noexcept {};
        bool (*vmcs_peek)(const void *vmcs, uint32_t field, uint64_t &out_val) noexcept {};
        bool (*vmcs_exit_store)(void *vmcs, uint32_t field, uint64_t val) noexcept {};
        bool (*vmcs_has_root)(const void *vmcs) noexcept {};
        bool (*vmcs_init)(void *vmcs, uint64_t vmxon_pa, uint64_t init_vmcs_pa, unsigned phys_bits) noexcept {};
        bool (*vmcs_can_bind_cleared)(const void *vmcs, uint64_t gpa) noexcept {};
        bool (*vmcs_bind_cleared)(void *vmcs, uint64_t gpa) noexcept {};
        bool (*vmcs_running)(const void *vmcs) noexcept {};
        uint64_t (*vmcs_current_gpa)(const void *vmcs) noexcept {};
        nested_vmx_status (*vmcs_execute)(void *vmcs, nested_vmx_op op, uint64_t operand, uint64_t field,
                                          uint64_t value, uint64_t in_rflags, uint64_t &out_value,
                                          uint64_t &out_rflags) noexcept {};
        uint64_t (*vmcs_entry_fail)(void *vmcs, uint32_t err, uint64_t in_rflags) noexcept {};
        bool (*vmcs_entry_fail_status)(void *vmcs, uint32_t err, uint64_t in_rflags, uint64_t &out_rflags) noexcept {};
        bool (*vmcs_entry_commit)(void *vmcs) noexcept {};
        bool (*vmcs_entry_cancel)(void *vmcs) noexcept {};
        bool (*vmcs_failed_entry_finish)(void *vmcs, uint32_t raw_reason, uint64_t qual) noexcept {};
        bool (*vmcs_failed_entry_reflect)(void *vmcs, uint32_t raw_reason, uint64_t qual) noexcept {};
        bool (*vmcs_return_from_l2)(void *vmcs) noexcept {};
        bool (*vmcs_invept_result)(void *vmcs, bool valid, uint64_t in_rflags, uint64_t &out_rflags,
                                   bool &out_ud) noexcept {};
        int (*invept_check_allcontexts)(uint64_t type, uint64_t eptp, uint64_t rsvd, unsigned phys_bits) noexcept {};
        bool (*preempt_ticks)(bool extended, bool timer_enabled, uint64_t deadline, uint64_t now_tsc,
                              uint64_t &out_ticks) noexcept {};

        /* Host platform primitives (injected from krnl). */
        bool (*alloc_page)(uint64_t &out_hpa, void *&out_va) noexcept {};
        bool (*try_free_page)(uint64_t hpa, void *va) noexcept {};
        uint32_t (*read_vmcs_revision)() noexcept {};
        uint64_t (*read_tsc)() noexcept {};
        unsigned (*phys_addr_bits)() noexcept {};
        bool (*guest_gpa_rw)(uint64_t gpa, void *buf, size_t len, bool write) noexcept {};
        bool (*gva_to_gpa)(uint64_t cr0, uint64_t cr3, uint64_t gva, uint64_t &out_gpa) noexcept {};
    };

    struct nested_vcpu_orchestrator {
        nested_backend_ops ops{};
        uint64_t l2_vmcs_hpa{};
        void *l2_vmcs_va{};
        uint64_t entry_saved_rflags{};
        uint64_t timer_deadline{};
        uint32_t entry_insn_len{};
        bool entry_pending{};
        bool timer_enabled{};
        bool l2_vmcs_allocated{};
        bool initialized{};

        void bind(const nested_backend_ops &backend_ops) noexcept;
        [[nodiscard]] bool read_msr(uint32_t msr, uint64_t &val) const noexcept;
        [[nodiscard]] exit_act handle_exit(vcpu &vc, const hv_exit &ex) noexcept;
        void recover_entry_fault(vcpu *vc, const hv_exit &ex, exit_act &act) noexcept;
        void on_quiesce(bool drained_l2) noexcept;
        [[nodiscard]] bool clear_l2_vmcs(hvcpu &hw) const noexcept;
        [[nodiscard]] bool release_l2_vmcs() noexcept;
    };

}  // namespace syle

#endif /* SYLE_VM_NESTED_ORCHESTRATOR_HPP */
