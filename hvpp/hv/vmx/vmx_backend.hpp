#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include "../abi/backend_ops.hpp"
#include "../abi/cpu_abi.h"
#include "../detail/hv_backend.hpp"
#include "../hv.hpp"
#include "ept.hpp"

struct lvh_context;
struct lvh_ops;

namespace syle {

    /* Static Intel VT-x backend descriptor (constinit, zero heap/RTTI). */
    [[nodiscard]] const abi::hv_backend_ops &vmx_backend_ops() noexcept;

    /* Wrap an existing Intel EPT instance in the vendor-neutral hv::mmu view. */


    namespace vmx {

        /* Concrete Intel VT-x + EPT backend satisfying detail::hv_backend. */
        struct backend {
                static constexpr hv_vendor vendor = hv_vendor::intel_vmx;
                static constexpr size_t kMaxPcpus = SYLE_HMP_MAX_LANES;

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
                        bool running{};
                        bool has_raw_controls{};
                };

                /* Attach / detach a pCPU's authoritative vmx_session transport. */
                static hv_status register_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept;
                static hv_status unregister_pcpu(uint32_t pcpu_id) noexcept;
                static hv_status set_pcpu_runner(uint32_t pcpu_id, void *run_ctx,
                                                 bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept,
                                                 bool (*enter)(void *ctx) noexcept) noexcept;

                static hv_status probe(hv_caps &caps) noexcept;
                static hv_status enable_pcpu(uint32_t pcpu_id) noexcept;
                static hv_status disable_pcpu(uint32_t pcpu_id) noexcept;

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
                static hv_status mmu_managed_borrow(uint32_t slot, hv::mmu &out) noexcept;
                static void mmu_managed_revoke(uint32_t slot) noexcept;
                static bool mmu_managed_can_edit(uint32_t slot) noexcept;
                static hv::mmu_rc mmu_managed_translate(uint32_t slot, uint64_t gpa, hv::mmu_map &out) noexcept;
                static uint64_t mmu_managed_root_token(uint32_t slot) noexcept;
                static bool mmu_managed_accepts_vcpu(uint32_t slot) noexcept;
                static hv_status mmu_managed_close(uint32_t slot) noexcept;
                static hv_status mmu_managed_release(uint32_t slot) noexcept;

                /* Single-ownership handle for a managed Stage-2 EPT space backed by the same
                 * vmx::ept registry as mmu_*. Non-copyable, non-movable; enforces drain-before-release
                 * (all vCPUs detached, sole borrowed hv::mmu view revoked, and EPT closed) before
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
                        [[nodiscard]] hv_status borrow_mmu(hv::mmu &out) noexcept;
                        void revoke_mmu() noexcept;
                        [[nodiscard]] bool can_edit() const noexcept;
                        [[nodiscard]] hv::mmu_rc translate(uint64_t gpa, hv::mmu_map &out) const noexcept;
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
                static hv_status cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept;
                static hv_status cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept;
                static hv_status cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept;
                static hv_status cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept;
                static hv_status cpu_get_xstate(cpu_state &cpu, hv_xstate &out) noexcept;
                static hv_status cpu_set_xstate(cpu_state &cpu, const hv_xstate &in) noexcept;
                static hv_status cpu_set_msr_swap_list(cpu_state &cpu, const hv_msr_swap_entry *entry_load,
                                                       size_t entry_count, const hv_msr_swap_entry *exit_store,
                                                       size_t exit_count) noexcept;
                static hv_status cpu_nested_enter_l2(cpu_state &cpu, uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa,
                                                     bool shadowing, uint64_t shadow_pa) noexcept;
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
        static_assert(sizeof(detail::hvcpu_impl<backend>) <= kHvCpuSlotBytes,
                      "hvcpu_impl<vmx::backend> must fit within kHvCpuSlotBytes");

    }  // namespace vmx

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
