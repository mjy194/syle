#pragma once
#include <hv/hv_types.hpp>

#include "ept.hpp"
#include "session.hpp"

struct nvmx;
struct nested_sparse_page;

namespace syle {
    struct hv_nested_l2_ctx;
    namespace detail { struct domain_core_test_access; }
}

namespace syle::vmx {

    inline constexpr uint64_t nested_ticks(bool extended, uint64_t deadline, uint64_t now, uint32_t shift,
                                           bool armed = true) noexcept {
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

    // Intel execution component embedded in one vp_impl. Pinning and the
    // public transition gate remain in the generic syle::vp; this class implements
    // Intel entry/exit, register state and hardware ownership inside that gate.
    class vp final {
        public:
            vp() noexcept = default;
            ~vp() noexcept;
            vp(const vp &) = delete;

            void set_host(const host_ops &host) noexcept;
            hv_status init(uint32_t vcpu_id, uint64_t root_token) noexcept;
            hv_status destroy() noexcept;
            hv_status can_bind(uint32_t pcpu_id) const noexcept;
            hv_status bind(uint32_t pcpu_id) noexcept;
            hv_status migrate(uint32_t target, int32_t &owner) noexcept;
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

            bool ept_linked() const noexcept {
                return _ept_link.attached();
            }

            uint64_t physical_vmcs() const noexcept {
                return vmcs_pa;
            }

            bool on_bound_core() const noexcept;
            bool quarantined() const noexcept;

            void bind_native_context(void *native) noexcept {
                native_ctx = native;
            }

            void bind_native_gprs(uint64_t *gpr) noexcept {
                native_gpr = gpr;
            }

            void bind_native_resume(uint32_t *resume) noexcept {
                native_resume = resume;
            }

            hv_status set_controls(const hv_cpu_controls &ctrl) noexcept;
            hv_status inject_event(const hv_event &ev) noexcept;
            hv_status request_irq_window(bool enable) noexcept;
            hv_status set_tpr_threshold(uint8_t threshold) noexcept;
            hv_status run(hv_exit &out_exit) noexcept;
            hv_status run_with_enter(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept;

        private:
            friend struct backend;
            friend struct nested_test_facade;
            friend struct syle::detail::domain_core_test_access;

            // Internal execution state, owned exclusively by vp and its
            // backend-private helpers.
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
            static uint64_t last_call_token;
            static uint64_t reserve_call_token() noexcept;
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
            uint64_t vapic_page_pa{};
            void *vapic_page_va{};
            void *native_ctx{};
            uint64_t *native_gpr{};
            uint32_t *native_resume{};

            struct remote_call_state {
                    vmx_session *sess{};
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
            // Failed allocation rollback can pin a session before binding, or
            // outlive unbinding. Only this VP can discharge that cleanup.
            int32_t retained_page_pcpu{-1};
            void retain_invalid_page(uint32_t target) noexcept;
            int32_t unconfirmed_pcpu{-1};
            int32_t msr_swap_owner_pcpu{-1};
            int32_t msr_bitmap_owner_pcpu{-1};
            int32_t vapic_owner_pcpu{-1};
            uint16_t msr_entry_count{};
            uint16_t msr_exit_count{};
            uint32_t raw_primary_controls{};
            uint32_t raw_secondary_controls{};
            hv_event pending_event{};
            hv_cpu_controls controls{};
            bool has_pending_event{};
            bool irq_window{};
            bool vmcs_cleared{};
            // Resident across an unconfirmed AP call. Only the owning worker
            // advances the hardware receipts until its token has retired.
            bool migrating{};
            bool migration_flush_pending{};
            uint16_t migration_vpid{};
            bool vmcs_allocated_via_host_pages{};
            bool msr_swap_allocated_via_host_pages{};
            bool msr_bitmap_allocated_via_host_pages{};
            bool vapic_allocated_via_host_pages{};
            bool running{};
            bool has_raw_controls{};
            uint8_t tpr_threshold{};
            mutable bool hw_msr_list_active{};
            mutable bool has_preempt_timer{};

            // Logical VMX and L2 execution records. No access to the pCPU
            // transport: only the enclosing vCPU can drive hardware.
            struct nested_ctx final {
                public:
                    nested_ctx() noexcept = default;
                    nested_ctx(const nested_ctx &) = delete;
                    enum class logical_op : uint32_t {
                        vmxon = 0,
                        vmxoff,
                        vmptrld,
                        vmptrst,
                        vmclear,
                        vmread,
                        vmwrite,
                        vmlaunch,
                        vmresume,
                        invept,
                        invvpid
                    };
                    enum class logical_status : uint32_t {
                        success = 0,
                        fail_invalid,
                        fail_valid,
                        fault_ud,
                        fault_gp,
                        unsupported,
                        entry_request
                    };

                    [[nodiscard]] bool active() const noexcept {
                        return _active;
                    }

                    // Trusted machine services only; the VMX state, timer and policy
                    // belong to this per-vCPU component. A granted page remains owned
                    // by the platform until out-of-turn teardown has retired VMCS02.
                    struct platform {
                            void *vmcs02_context{};
                            bool (*acquire_vmcs02)(void *, uint64_t &, void *&) noexcept {};
                            uint64_t (*read_tsc)() noexcept {};
                            unsigned (*phys_addr_bits)() noexcept {};
                            void *mem_context{};
                            bool (*guest_gpa_rw)(void *, uint64_t, void *, size_t, bool) noexcept {};
                            bool (*gva_to_gpa)(void *, uint64_t, uint64_t, uint64_t, uint64_t &) noexcept {};
                            bool extended{};
                            bool timer{};
                    };

                    bool attach_vmcs12(const platform *services = nullptr) noexcept;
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
                    logical_status vmcs_execute(logical_op op, uint64_t operand, uint64_t field, uint64_t value,
                                                uint64_t flags, uint64_t &out_value, uint64_t &out_flags) noexcept;

                private:
                    friend class vp;
                    nested_ctx &operator=(const nested_ctx &) =
                        default;  // vCPU resets only after releasing owned resources.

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
                    void read_l2_controls(hv_nested_l2_ctx &) const noexcept;
                    void invalidate_capture(uint32_t pcpu_id) noexcept;

                    static logical_slot _vmcs12_slots[];
                    static l2_sync_staging _sync[kHvMaxPcpus];
                    static l2_ept02_slot _ept02_pool[];
                    l2_ept02_slot *ept02() noexcept;
                    void release_ept02() noexcept;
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
                    bool _sync_failed{};
                    uint8_t _ept02_id{}; // One-based pool index, zero when detached.
            };

            using turn_state = nested_ctx::turn_state;
            using logical_op = nested_ctx::logical_op;
            using logical_status = nested_ctx::logical_status;
            bool destroy_ept02() noexcept;
            bool ensure_ept02(uint64_t eptp12) noexcept;
            bool refill_ept02(const ept::run_permit &turn, uint64_t qual, uint64_t gpa) noexcept;
            void capture_exit(const session &, bool entry_failed) noexcept;
            static bool sync_l2_call(void *) noexcept;
            hv_status sync_l2_ctx(uint64_t l2_exec_vmcs_pa, const hv_nested_l2_ctx &ctx) noexcept;
            hv_status get_l2(hv_gprs &out_gprs, hv_sregs &out_sregs, uint32_t *out_act,
                             uint32_t *out_intr) const noexcept;
            hv_status reflect_l2(const hv_exit &ex, void *state,
                                 bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                                 bool (*store)(void *, uint32_t, uint64_t) noexcept,
                                 uint64_t (*current)(const void *) noexcept,
                                 bool (*returned)(void *) noexcept) noexcept;
            hv_status clear_l2(uint64_t l2_exec_vmcs_pa) noexcept;
            hv_status enter_l2(uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa, bool shadowing,
                               uint64_t shadow_pa) noexcept;
            hv_status invalidate_ept02() noexcept;
            hv_status drain_l2() noexcept;
            hv_status consume_exit(hv_exit &) noexcept;
            hv_status handle_l1_instruction(turn_state &, const hv_exit &) noexcept;
            hv_status handle_l2_exit(turn_state &, const hv_exit &) noexcept;
            hv_status prepare_entry(turn_state &, const hv_gprs &, const hv_sregs &) noexcept;
            hv_status resume_timer_slice(uint64_t vmcs02, const hv_gprs &, const hv_sregs &, uint32_t activity,
                                         uint32_t interruptibility, uint64_t ticks) noexcept;
            bool recover_entry_fault(syle::vp *, const hv_exit &) noexcept;
            hv_status enter_once(hv_exit &, bool (*)(void *)) noexcept;
            static bool msr_swap_call_fn(void *) noexcept;
            static bool vmclear_call_fn(void *) noexcept;
            static bool bind_call_fn(void *) noexcept;
            static bool migrate_from(void *) noexcept;
            static bool migrate_to(void *) noexcept;
            static bool drain_migration(void *) noexcept;
            bool flush_migration(session &) noexcept;
            void compute_effective_controls(const hv_cpu_controls &ctrl, bool irq_win, bool update_managed,
                                            uint32_t &primary, uint32_t &secondary) const noexcept;
            bool write_controls_to_vmcs(const vmx_ops &ops, const hv_cpu_controls &ctrl, bool irq_win,
                                        bool update_managed = false) const noexcept;
            bool write_msr_swap_to_vmcs(const vmx_ops &ops) const noexcept;
            bool snapshot_live_vmcs(const session &slot, bool strict, bool *fresh_progress = nullptr) noexcept;
            bool sync_full_vmcs(const vmx_ops &ops, const vmx_host &host) const noexcept;
            hv_status run_on_pcpu(uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx) noexcept;
            bool check_unconfirmed_retired() noexcept;
            bool release_vmcs_page(vmx_session *owner_sess) noexcept;
            bool release_msr_swap_page(vmx_session *owner_sess) noexcept;
            void populate_msr_swap_page() const noexcept;
            hv_status ensure_msr_swap_page(vmx_session &sess, uint32_t target_pcpu) noexcept;
            bool release_msr_bitmap_page(vmx_session *owner_sess) noexcept;
            hv_status ensure_msr_bitmap_page(vmx_session &sess, uint32_t target_pcpu) noexcept;
            bool release_vapic_page(vmx_session *owner_sess) noexcept;
            hv_status ensure_vapic_page(vmx_session &sess, uint32_t target_pcpu) noexcept;
            static bool l2_ept_page_alloc(void *ctx, ::nested_sparse_page *page) noexcept;
            static bool l2_ept_page_free(void *ctx, ::nested_sparse_page page) noexcept;
            static bool l2_ept_flush(void *ctx, uint64_t eptp) noexcept;
            static bool vmcs12_peek_cb(const void *state, uint32_t field, uint64_t &val) noexcept;
            static bool vmcs12_exit_store_cb(void *state, uint32_t field, uint64_t val) noexcept;
            static uint64_t vmcs12_current_gpa_cb(const void *state) noexcept;
            static bool vmcs12_return_from_l2_cb(void *state) noexcept;
            bool restore_l1_host_state_from_vmcs12(const void *vmcs,
                                                   bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                                                   hv_gprs &regs) noexcept;
            hv_status ensure_current_vmcs(session &, bool allow_l2 = false, session::vmcs_ref *ref = nullptr) noexcept;
            hv_status unbind_impl(bool skip_snapshot) noexcept;
            ept::cpu_link _ept_link{};
            nested_ctx _nested{};
            vp &operator=(const vp &) = default;
    };

}  // namespace syle::vmx
