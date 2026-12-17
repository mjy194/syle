#pragma once
#include <hv/hv_types.hpp>

struct nvmx;
namespace syle { class hvcpu; struct hv_nested_l2_config; }

namespace syle::vmx {

    class vcpu;
    class pcpu;

    // VMX-private, one per vCPU. VMCS12 is L1's logical model; VMCS02 and
    // its EPT02 are hardware execution state. The large address-stable
    // records remain in bounded private pools, never in the HVM/HVCPU ABI.
    class nested final {
        public:
            nested() noexcept = default;
            nested(const nested &) = delete;
            enum class logical_op : uint32_t {
                vmxon = 0, vmxoff, vmptrld, vmptrst, vmclear, vmread, vmwrite, vmlaunch, vmresume, invept, invvpid
            };
            enum class logical_status : uint32_t {
                success = 0, fail_invalid, fail_valid, fault_ud, fault_gp, unsupported, entry_request
            };

            [[nodiscard]] bool active() const noexcept { return _active; }
            hv_status sync_l2(vcpu &cpu, uint64_t l2_exec_vmcs_pa, const hv_gprs &l2_gprs, const hv_sregs &l2_sregs) noexcept;
            hv_status sync_l2_config(vcpu &cpu, uint64_t l2_exec_vmcs_pa, const hv_nested_l2_config &cfg) noexcept;
            hv_status get_l2(const vcpu &cpu, hv_gprs &out_gprs, hv_sregs &out_sregs, uint32_t *out_act, uint32_t *out_intr) const noexcept;
            hv_status reflect_l2(vcpu &cpu, const hv_exit &ex, void *state, bool (*peek)(const void *, uint32_t, uint64_t &) noexcept, bool (*store)(void *, uint32_t, uint64_t) noexcept, uint64_t (*current)(const void *) noexcept, bool (*returned)(void *) noexcept) noexcept;
            hv_status clear_l2(vcpu &cpu, uint64_t l2_exec_vmcs_pa) noexcept;
            hv_status enter_l2(vcpu &cpu, uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa, bool shadowing, uint64_t shadow_pa) noexcept;
            hv_status invalidate_ept02(vcpu &cpu) noexcept;
            hv_status drain_l2(vcpu &cpu) noexcept;
            // Trusted machine services only; the VMX state, timer and policy
            // belong to this per-vCPU component. A granted page remains owned
            // by the platform until out-of-turn teardown has retired VMCS02.
            struct platform {
                    void *vmcs02_context{};
                    bool (*acquire_vmcs02)(void *, uint64_t &, void *&) noexcept {};
                    uint64_t (*read_tsc)() noexcept {};
                    unsigned (*phys_addr_bits)() noexcept {};
                    bool (*guest_gpa_rw)(uint64_t, void *, size_t, bool) noexcept {};
                    bool (*gva_to_gpa)(uint64_t, uint64_t, uint64_t, uint64_t &) noexcept {};
                    bool extended{};
                    bool timer{};
            };
            bool attach_vmcs12(const platform *services = nullptr) noexcept;
            static uint64_t timer_ticks(bool extended, uint64_t deadline, uint64_t now,
                                        uint32_t shift, bool armed = true) noexcept {
                uint64_t quantum = extended ? (UINT64_C(1) << 21) : (UINT64_C(1) << 16);
                if (armed) {
                    if (now >= deadline)
                        return 0u;
                    if (deadline - now >= 2000u)
                        quantum <<= 3;
                }
                const uint64_t ticks = quantum >> shift;
                return ticks ? ticks : 1u;
            }
            bool recover_entry_fault(hvcpu *, const hv_exit &) noexcept;
            bool runtime_profile(bool &extended, bool &timer) const noexcept;
            void on_quiesce(bool drained_l2) noexcept;
            bool vmcs_init(uint64_t on_region, uint64_t vmcs_region, uint32_t phys_bits) noexcept;
            bool vmcs_running() const noexcept;
            bool vmcs_entry_fail_status(uint32_t error, uint64_t rflags, uint64_t &out_flags) noexcept;
            bool vmcs_has_root() const noexcept;
            bool vmcs_can_bind_cleared(uint64_t operand) const noexcept;
            bool vmcs_bind_cleared(uint64_t operand) noexcept;
            uint64_t vmcs_current_gpa() const noexcept;
            bool vmcs_peek(uint32_t field, uint64_t &val) const noexcept;
            bool vmcs_exit_store(uint32_t field, uint64_t val) noexcept;
            bool vmcs_failed_entry_finish(uint32_t reason, uint64_t qual) noexcept;
            bool vmcs_failed_entry_reflect(uint32_t reason, uint64_t qual) noexcept;
            bool vmcs_entry_cancel() noexcept;
            bool vmcs_entry_commit() noexcept;
            bool vmcs_return_from_l2() noexcept;
            bool vmcs_invept_result(bool valid, uint64_t rflags, uint64_t &out_flags, bool &out_ud) noexcept;
            uint64_t vmcs_entry_fail(uint32_t error, uint64_t rflags) noexcept;
            logical_status vmcs_execute(logical_op op, uint64_t operand, uint64_t field, uint64_t value, uint64_t flags, uint64_t &out_value, uint64_t &out_flags) noexcept;

        private:
            friend class vcpu;
            nested &operator=(const nested &) = default; // vCPU resets only after releasing owned resources.
            struct turn_state {
                    platform ops{};
                    uint64_t vmcs02_grant{};
                    uint64_t saved_rflags{};
                    uint64_t timer_deadline{};
                    uint32_t entry_insn_len{};
                    bool configured{};
                    bool entry_pending{};
                    bool timer_armed{};
                    bool initialized{};
            };
            struct logical_slot;
            struct l2_sync_staging;
            struct l2_ept02_slot;

            nvmx *logical() noexcept;
            const nvmx *logical() const noexcept;
            void release_vmcs12() noexcept;
            bool confirm_hardware_entry() noexcept;
            hv_status consume_exit(vcpu &, hv_exit &) noexcept;
            hv_status handle_l1_instruction(vcpu &, turn_state &, const hv_exit &) noexcept;
            hv_status handle_l2_exit(vcpu &, turn_state &, const hv_exit &) noexcept;
            hv_status prepare_entry(vcpu &, turn_state &, const hv_gprs &, const hv_sregs &) noexcept;
            hv_status resume_timer_slice(vcpu &, uint64_t vmcs02, const hv_gprs &, const hv_sregs &,
                                         uint32_t activity, uint32_t interruptibility, uint64_t ticks) noexcept;
            void read_l2_controls(hv_nested_l2_config &) const noexcept;
            void invalidate_capture(uint32_t pcpu_id) noexcept;
            void capture_exit(const vcpu &, const pcpu &, bool entry_failed) noexcept;
            static bool sync_l2_call(void *) noexcept;
            l2_ept02_slot *ept02_on(const vcpu &) noexcept;
            bool ensure_ept02(vcpu &, uint64_t eptp12) noexcept;
            bool refill_ept02(vcpu &, uint64_t qual, uint64_t gpa) noexcept;
            bool destroy_ept02() noexcept;

            static logical_slot _vmcs12_slots[];
            static l2_sync_staging _sync[kHvMaxPcpus];
            static l2_ept02_slot _ept02[kHvMaxPcpus];
            logical_slot *_l1{};
            uint64_t _parent_l1_gpa{};
            uint64_t _exec_pa{};
            uint64_t _shadow_pa{};
            uint64_t _cleared_pa{};
            uint64_t _hardware_pa{};
            uint32_t _saved_l1_resume{};
            int32_t _active_pcpu{-1};
            bool _active{};
            bool _shadowing_enabled{};
            bool _launched{};
    };

}  // namespace syle::vmx
