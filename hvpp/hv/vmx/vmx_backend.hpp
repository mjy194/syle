#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include "../backend/hv_backend.hpp"
#include <hv/hv.hpp>
#include "ept.hpp"

struct lvh_context;
struct lvh_ops;

namespace syle {

    /* Explicit Nested VMCS boundary state: separates L1 logical virtual VMCS identity,
     * optional hardware VMCS shadowing (acceleration only), and L0 active L2 execution VMCS. */
    struct hv_nested_state {
            uint64_t l1_virtual_vmcs_gpa{};
            uint64_t l2_exec_vmcs_pa{};
            uint64_t shadow_vmcs_pa{};
            bool l2_active{};
            bool shadowing_enabled{};
    };

    /* Wrap an existing Intel EPT instance in the vendor-neutral hv_mmu view. */


    namespace vmx {

        /* Concrete Intel VT-x + EPT backend satisfying detail::hv_backend. */
        struct backend {
                static constexpr hv_vendor vendor = hv_vendor::intel_vmx;
                static constexpr size_t kMaxPcpus = kHvMaxPcpus;

                /* Per-pCPU transport binding onto the single authoritative lvh_context / vmx_session.
                 * vmread / enter are optional (required only for cpu_run). */
                struct pcpu_transport {
                        lvh_context *session{};
                        const lvh_ops *ops{};
                        void *run_ctx{};
                        bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept {};
                        bool (*enter)(void *ctx) noexcept {};
                        uint64_t xstate_cap_mask{kHvXstateCapXcr0 | kHvXstateCapFxsave};
                        bool (*enter_native)(void *native_ctx) noexcept {};
                        uint64_t (*current_vmcs)(void *ctx) noexcept {};
                        bool (*switch_vmcs)(void *ctx, uint64_t from_pa, uint64_t to_pa) noexcept {};
                        bool (*xstate_save)(void *ctx, hv_xstate *out) noexcept {};
                        bool (*xstate_load)(void *ctx, const hv_xstate *in, bool is_guest) noexcept {};
                        bool (*read_msr)(void *ctx, uint32_t msr, uint64_t *out) noexcept {};
                        bool (*write_msr)(void *ctx, uint32_t msr, uint64_t val) noexcept {};
                        bool (*rebind_native_fault)(void *native_ctx, uint32_t pcpu_id) noexcept {};
                };

                struct cpu_state {
                        hv_xstate xstate{};
                        smp_ops smp{};
                        page_allocator_ops pages{};
                        hv_gprs gprs{};
                        hv_sregs sregs{};
                        hv_nested_state nested{};
                        hv_msr_swap_entry msr_entry_load[kHvMaxMsrSwapEntries]{};
                        hv_msr_swap_entry msr_exit_store[kHvMaxMsrSwapEntries]{};
                        uint64_t eptp{};
                        uint64_t vmcs_pa{};
                        uint64_t l2_vmcs_cleared_pa{};
                        uint64_t l2_vmcs_hw_pa{};
                        uint32_t saved_l1_resume{};
                        bool l2_launched{};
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
                        int32_t l2_vmcs_active_pcpu{-1};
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
                };

                /* Attach / detach a pCPU's authoritative vmx_session transport. */
                static hv_status register_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept;
                static hv_status unregister_pcpu(uint32_t pcpu_id) noexcept;
                static hv_status set_pcpu_runner(uint32_t pcpu_id, void *run_ctx,
                                                 bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept,
                                                 bool (*enter)(void *ctx) noexcept) noexcept;

                static hv_status open_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept;
                static hv_status close_pcpu(uint32_t pcpu_id) noexcept;

                static hv_status probe(hv_caps &caps) noexcept;
                static hv_status enable_pcpu(uint32_t pcpu_id) noexcept;
                static hv_status disable_pcpu(uint32_t pcpu_id) noexcept;

                /* Native pCPU lifecycle & entry-context helpers for machine assembly. */
                struct native_mem_ops {
                        void *context{};
                        uint64_t (*alloc_page)(void *){};
                        bool (*free_page)(void *, uint64_t){};
                        void *(*map_page)(void *, uint64_t){};
                        bool (*map_page_rw)(void *, uint64_t){};
                };
                static constexpr size_t kNativeEntryCtxBytes = 256u;
                static hv_status open_native_pcpu(uint32_t pcpu_id, const native_mem_ops &mem_ops) noexcept;
                static hv_status close_native_pcpu(uint32_t pcpu_id) noexcept;
                static bool native_pcpu_active(uint32_t pcpu_id) noexcept;
                static bool invept_native_pcpu(uint32_t pcpu_id, uint64_t eptp) noexcept;
                static void bind_native_entry_area(hvcpu &hw, void *storage, size_t bytes) noexcept;

                static hv_status mmu_init(const host_ops &ops, const hv_caps &caps, uint16_t space_id,
                                          uint64_t &root_pa, uint64_t &root_token) noexcept;
                static hv_status mmu_destroy(uint64_t root_pa) noexcept;
                static hv_status mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size,
                                         mem_perm perm) noexcept;
                static hv_status mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept;
                static hv_status mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept;
                static hv_status mmu_flush(uint16_t space_id, uint64_t root_token) noexcept;

                /* Managed Stage-2 EPT hooks consumed by hvmem via detail::mmu_dispatch. */
                static hv_status mmu_managed_acquire(uint32_t &out_slot) noexcept;
                static hv_status mmu_managed_init(uint32_t slot, unsigned phys_addr_bits,
                                                  const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                                  uint64_t &out_root_pa, uint64_t &out_root_token) noexcept;
                static hv_status mmu_managed_borrow(uint32_t slot, hv_mmu &out) noexcept;
                static void mmu_managed_revoke(uint32_t slot) noexcept;
                static bool mmu_managed_can_edit(uint32_t slot) noexcept;
                static hv_mmu_rc mmu_managed_translate(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept;
                static uint64_t mmu_managed_root_token(uint32_t slot) noexcept;
                static bool mmu_managed_accepts_vcpu(uint32_t slot) noexcept;
                static hv_status mmu_managed_close(uint32_t slot) noexcept;
                static hv_status mmu_managed_release(uint32_t slot) noexcept;

                /* Single-ownership handle for a managed Stage-2 EPT space backed by the same
                 * vmx::ept registry as mmu_*. Non-copyable, non-movable; enforces drain-before-release
                 * (all vCPUs detached, sole borrowed hv_mmu view revoked, and EPT closed) before
                 * destroying EPT state. Destroying a live handle fails closed. */
                class stage2_space final {
                    public:
                        stage2_space() noexcept = default;
                        ~stage2_space() noexcept;
                        stage2_space(const stage2_space &) = delete;
                        stage2_space &operator=(const stage2_space &) = delete;
                        stage2_space(stage2_space &&) = delete;
                        stage2_space &operator=(stage2_space &&) = delete;

                        [[nodiscard]] bool active() const noexcept {
                            return _slot != kInvalidSlot;
                        }
                        [[nodiscard]] hv_status acquire() noexcept;
                        [[nodiscard]] hv_status init(const ept_caps &caps, const hv_ept_pages &pages,
                                                     const ept_control &ctrl, uint64_t &out_eptp) noexcept;
                        [[nodiscard]] hv_status borrow_mmu(hv_mmu &out) noexcept;
                        void revoke_mmu() noexcept;
                        [[nodiscard]] bool can_edit() const noexcept;
                        [[nodiscard]] hv_mmu_rc translate(uint64_t gpa, hv_mmu_map &out) const noexcept;
                        [[nodiscard]] hv_status close() noexcept;
                        [[nodiscard]] hv_status release() noexcept;

                    private:
                        static constexpr uint32_t kInvalidSlot = UINT32_MAX;
                        uint32_t _slot{kInvalidSlot};
                };

                static void cpu_set_host_ops(cpu_state &cpu, const host_ops &host) noexcept;
                static hv_status cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept;
                static hv_status cpu_destroy(cpu_state &cpu) noexcept;
                static hv_status cpu_can_bind(const cpu_state &cpu, uint32_t pcpu_id) noexcept;
                static hv_status cpu_bind(cpu_state &cpu, uint32_t pcpu_id) noexcept;
                static hv_status cpu_unbind(cpu_state &cpu) noexcept;
                static hv_status cpu_unbind_for_destroy(cpu_state &cpu) noexcept;
                static hv_status cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept;
                static hv_status cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept;
                // Retire only RIP and accumulator while HVCPU owns the verified pending receipt.
                static hv_status cpu_commit_scalar_pio(cpu_state &cpu, uint64_t next_rip, uint64_t rax) noexcept;
                static hv_status cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept;
                static hv_status cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept;
                static hv_status cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept;
                static hv_status cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept;
                static hv_status cpu_get_xstate(cpu_state &cpu, hv_xstate &out) noexcept;
                static hv_status cpu_set_xstate(cpu_state &cpu, const hv_xstate &in) noexcept;
                static hv_status cpu_set_msr_swap_list(cpu_state &cpu, const hv_msr_swap_entry *entry_load,
                                                       size_t entry_count, const hv_msr_swap_entry *exit_store,
                                                       size_t exit_count) noexcept;
                static hv_status cpu_nested_sync_l2_vmcs_config(cpu_state &cpu, uint64_t l2_exec_vmcs_pa,
                                                                const hv_nested_l2_config &cfg) noexcept;
                static hv_status cpu_nested_sync_l2_vmcs(cpu_state &cpu, uint64_t l2_exec_vmcs_pa,
                                                         const hv_gprs &l2_gprs, const hv_sregs &l2_sregs) noexcept;
                static hv_status cpu_nested_get_l2_state(const cpu_state &cpu, hv_gprs &out_gprs,
                                                         hv_sregs &out_sregs, uint32_t *out_act,
                                                         uint32_t *out_intr) noexcept;
                // Called with the HVCPU transition held after leaving physical
                // VMX execution. Save selected VMCS12 and restore L1 as one operation.
                static hv_status cpu_finish_nested_l2(cpu_state &cpu, const hv_exit &ex, void *state,
                    bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                    bool (*store)(void *, uint32_t, uint64_t) noexcept,
                    uint64_t (*current)(const void *) noexcept, bool (*returned)(void *) noexcept) noexcept;
                static hv_status cpu_nested_clear_l2_vmcs(cpu_state &cpu, uint64_t l2_exec_vmcs_pa) noexcept;
                static hv_status cpu_nested_enter_l2(cpu_state &cpu, uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa,
                                                     bool shadowing, uint64_t shadow_pa) noexcept;
                static hv_status cpu_nested_invalidate_ept(cpu_state &cpu) noexcept;
                static hv_status cpu_nested_drain_l2(cpu_state &cpu) noexcept;
                static bool cpu_nested_l2_active(const cpu_state &cpu) noexcept;
                static uint64_t cpu_vmcs_pa(const cpu_state &cpu) noexcept { return cpu.vmcs_pa; }
                static bool cpu_on_bound_pcpu(const cpu_state &cpu) noexcept;
                static bool cpu_is_quarantined(const cpu_state &cpu) noexcept;
                static void cpu_set_native_ctx(cpu_state &cpu, void *native) noexcept { cpu.native_ctx = native; }
                static void cpu_set_native_gpr(cpu_state &cpu, uint64_t *gpr) noexcept { cpu.native_gpr = gpr; }
                static void cpu_set_native_resume(cpu_state &cpu, uint32_t *resume) noexcept { cpu.native_resume = resume; }
                static bool owns_vmcs_page(uint64_t vmcs_pa) noexcept;
                static hv_status cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept;
                static hv_status cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept;
                static hv_status cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept;
                static hv_status cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept;
                static hv_status cpu_run_with_enter(cpu_state &, hv_exit &, bool (*)(void *)) noexcept;

                /* Nested VMX facade for machine assembly (keeps nested headers private to hv/vmx). */
                enum class nested_op : uint32_t {
                    vmxon = 0, vmxoff, vmptrld, vmptrst, vmclear, vmread, vmwrite, vmlaunch, vmresume, invept, invvpid
                };
                enum class nested_exec_status : uint32_t {
                    success = 0, fail_invalid, fail_valid, fault_ud, fault_gp, unsupported, entry_request
                };
                struct nested_vmcs_storage {
                        alignas(8) uint8_t bytes[1088]{};
                };
                static constexpr uint32_t kDefaultNestedTimerShift = 4u;
                static bool nested_capability_msr(uint32_t msr, bool extended_profile, bool vmx_timer_enabled,
                                                  uint64_t &val) noexcept;
                static bool nested_preempt_ticks(bool extended_profile, bool timer_enabled, uint64_t timer_deadline,
                                                 uint64_t now_tsc, uint64_t &ticks_out) noexcept;
                static int nested_invept_check_allcontexts(uint64_t type, uint64_t eptp, uint64_t high,
                                                           uint32_t maxphys) noexcept;
                static bool nested_vmcs_init(nested_vmcs_storage &s, uint64_t on_region, uint64_t vmcs_region,
                                             uint32_t phys_bits) noexcept;
                static bool nested_vmcs_has_root(const nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_running(const nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_entry_fail_status(nested_vmcs_storage &s, uint32_t error,
                                                          uint64_t rflags, uint64_t &out_flags) noexcept;
                static bool nested_vmcs_can_bind_cleared(const nested_vmcs_storage &s, uint64_t operand) noexcept;
                static bool nested_vmcs_bind_cleared(nested_vmcs_storage &s, uint64_t operand) noexcept;
                static uint64_t nested_vmcs_current_gpa(const nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_peek(const nested_vmcs_storage &s, uint32_t field, uint64_t &val) noexcept;
                static bool nested_vmcs_exit_store(nested_vmcs_storage &s, uint32_t field, uint64_t val) noexcept;
                static bool nested_vmcs_failed_entry_finish(nested_vmcs_storage &s, uint32_t reason,
                                                            uint64_t qual) noexcept;
                static bool nested_vmcs_failed_entry_reflect(nested_vmcs_storage &s, uint32_t reason,
                                                             uint64_t qual) noexcept;
                static bool nested_vmcs_entry_cancel(nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_entry_commit(nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_return_from_l2(nested_vmcs_storage &s) noexcept;
                static bool nested_vmcs_invept_result(nested_vmcs_storage &s, bool valid, uint64_t rflags,
                                                      uint64_t &out_flags, bool &out_ud) noexcept;
                static uint64_t nested_vmcs_entry_fail(nested_vmcs_storage &s, uint32_t error,
                                                       uint64_t rflags) noexcept;
                static nested_exec_status nested_vmcs_execute(nested_vmcs_storage &s, nested_op op, uint64_t operand,
                                                              uint64_t field, uint64_t value, uint64_t flags,
                                                              uint64_t &out_value, uint64_t &out_flags) noexcept;
        };

        static_assert(detail::hv_backend<backend>, "vmx::backend must satisfy detail::hv_backend");
        static_assert(detail::has_managed_stage2<backend>,
                      "vmx::backend must satisfy detail::has_managed_stage2");
        static_assert(detail::has_cpu_xstate<backend>, "vmx::backend must satisfy detail::has_cpu_xstate");
        static_assert(detail::has_cpu_msr_swap_list<backend>,
                      "vmx::backend must satisfy detail::has_cpu_msr_swap_list");
        static_assert(detail::has_cpu_can_bind<backend>, "vmx::backend must satisfy detail::has_cpu_can_bind");
        static_assert(detail::has_cpu_nested_boundary<backend>,
                      "vmx::backend must satisfy detail::has_cpu_nested_boundary");
        static_assert(detail::has_cpu_vmcs_pa<backend>,
                      "vmx::backend must satisfy detail::has_cpu_vmcs_pa");
        static_assert(detail::has_cpu_on_bound_pcpu<backend>,
                      "vmx::backend must satisfy detail::has_cpu_on_bound_pcpu");
        static_assert(sizeof(detail::hvcpu_impl<backend>) <= detail::kHvmCpuBackingBytes &&
                      alignof(detail::hvcpu_impl<backend>) <= detail::kHvmCpuBackingAlign,
                      "hvcpu_impl<vmx::backend> must fit the fixed HVM CPU backing");

    }  // namespace vmx

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
