#pragma once
#include <hv/hv_types.hpp>
#include "nested.hpp"

struct lvh_context;

namespace syle::vmx {

    // Intel execution component embedded in one hvcpu_impl. Pinning and the
    // public transition gate remain in the generic hvcpu; this class implements
    // Intel entry/exit, register state and hardware ownership inside that gate.
    class vcpu final {
        public:
            vcpu() noexcept = default;
            vcpu(const vcpu &) = delete;

            void set_host(const host_ops &host) noexcept;
            hv_status init(uint32_t vcpu_id, uint64_t root_token) noexcept;
            hv_status destroy() noexcept;
            hv_status can_bind(uint32_t pcpu_id) const noexcept;
            hv_status bind(uint32_t pcpu_id) noexcept;
            hv_status unbind() noexcept;
            hv_status unbind_for_destroy() noexcept;
            hv_status get_regs(hv_gprs &out) noexcept;
            hv_status set_regs(const hv_gprs &in) noexcept;
            hv_status commit_scalar_pio(uint64_t next_rip, uint64_t rax) noexcept;
            hv_status get_sregs(hv_sregs &out) noexcept;
            hv_status set_sregs(const hv_sregs &in) noexcept;
            hv_status get_msr(uint32_t msr, uint64_t &val) noexcept;
            hv_status set_msr(uint32_t msr, uint64_t val) noexcept;
            hv_status get_xstate(hv_xstate &out) noexcept;
            hv_status set_xstate(const hv_xstate &in) noexcept;
            hv_status set_msr_swap_list(const hv_msr_swap_entry *entry_load, size_t entry_count,
                                        const hv_msr_swap_entry *exit_store, size_t exit_count) noexcept;

            bool nested_l2_active() const noexcept;
            uint64_t physical_vmcs() const noexcept { return vmcs_pa; }
            bool on_bound_core() const noexcept;
            bool quarantined() const noexcept;
            void bind_native_context(void *native) noexcept { native_ctx = native; }
            void bind_native_gprs(uint64_t *gpr) noexcept { native_gpr = gpr; }
            void bind_native_resume(uint32_t *resume) noexcept { native_resume = resume; }
            hv_status set_controls(const hv_cpu_controls &ctrl) noexcept;
            hv_status inject_event(const hv_event &ev) noexcept;
            hv_status request_irq_window(bool enable) noexcept;
            hv_status run(hv_exit &out_exit) noexcept;
            hv_status run_with_enter(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept;

            [[nodiscard]] nested &nested_state() noexcept { return _nested; }
            [[nodiscard]] const nested &nested_state() const noexcept { return _nested; }

            // Shared only by this backend's low-level callbacks / native tests.
            hv_xstate xstate{};
            smp_ops smp{};
            page_allocator_ops pages{};
            hv_gprs gprs{};
            hv_sregs sregs{};
            hv_msr_swap_entry msr_entry_load[kHvMaxMsrSwapEntries]{};
            hv_msr_swap_entry msr_exit_store[kHvMaxMsrSwapEntries]{};
            uint64_t eptp{};
            uint64_t vmcs_pa{};
            void *vmcs_va{};
            uint64_t next_call_token{1};
            uint64_t unconfirmed_call_token{0};
            uint64_t xstate_required_mask{kHvXstateCapXcr0};
            uint64_t msr_star{};
            uint64_t msr_lstar{};
            uint64_t msr_cstar{};
            uint64_t msr_sfmask{};
            uint64_t msr_kernel_gs_base{};
            uint64_t msr_tsc_aux{};
            uint64_t msr_pat{};
            uint64_t msr_apic_base{};
            uint64_t msr_swap_pa{};
            void *msr_swap_va{};
            uint64_t msr_bitmap_pa{};
            void *msr_bitmap_va{};
            void *nested_ctx{};
            void *native_ctx{};
            uint64_t *native_gpr{};
            uint32_t *native_resume{};
            struct remote_call_state {
                    lvh_context *sess{};
                    uint64_t vmcs_pa{};
                    uint64_t msr_swap_pa{};
                    uint32_t pcpu_id{};
                    uint8_t msr_entry_count{};
                    uint8_t msr_exit_count{};
                    uint8_t prev_msr_entry_count{};
                    uint8_t prev_msr_exit_count{};
                    bool vmcs_active_on_fail{};
                    bool skip_snapshot{};
                    bool snapshot_failed{};
            };
            remote_call_state remote_call{};
            uint32_t vcpu_id{};
            int32_t pcpu_id{-1};
            int32_t vmcs_owner_pcpu{-1};
            int32_t vmcs_active_pcpu{-1};
            int32_t unconfirmed_pcpu{-1};
            int32_t msr_swap_owner_pcpu{-1};
            int32_t msr_bitmap_owner_pcpu{-1};
            int32_t ept_slot_idx{-1};
            uint32_t msr_entry_count{};
            uint32_t msr_exit_count{};
            uint32_t raw_primary_controls{};
            uint32_t raw_secondary_controls{};
            hv_event pending_event{};
            hv_cpu_controls controls{};
            bool has_pending_event{};
            bool irq_window{};
            bool vmcs_cleared{};
            bool ept_tracked{};
            bool vmcs_allocated_via_host_pages{};
            bool msr_swap_allocated_via_host_pages{};
            bool msr_bitmap_allocated_via_host_pages{};
            bool running{};
            bool has_raw_controls{};

        private:
            friend class nested;
            hv_status enter_once(hv_exit &, bool (*)(void *)) noexcept;
            static bool msr_swap_call_fn(void *) noexcept;
            static bool vmclear_call_fn(void *) noexcept;
            static bool bind_call_fn(void *) noexcept;
            hv_status ensure_current_vmcs(pcpu &, bool allow_l2 = false) noexcept;
            hv_status unbind_impl(bool skip_snapshot) noexcept;
            nested _nested{};
            vcpu &operator=(const vcpu &) = default;
    };

}  // namespace syle::vmx
