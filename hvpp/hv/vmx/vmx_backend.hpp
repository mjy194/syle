#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include <hv/hv.hpp>

#include "../backend/hv_backend.hpp"
#include "ept.hpp"
#include "session.hpp"
#include "vp.hpp"

namespace syle {

    namespace vmx {

        /* Concrete Intel VT-x + EPT backend satisfying detail::hv_backend. */
        struct backend {
                static constexpr hv_vendor vendor = hv_vendor::intel_vmx;
                static constexpr size_t kMaxPcpus = kHvMaxPcpus;

                using pcpu_transport = session::transport_ops;
                using cpu_state = vp;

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
                static hv_status enable_pcpu(uint32_t pcpu_id, bool &retained) noexcept;
                static hv_status disable_pcpu(uint32_t pcpu_id) noexcept;

                /* Native pCPU lifecycle & entry-context helpers for machine assembly. */
                static constexpr size_t kNativeEntryCtxBytes = 256u;
                static hv_status open_native_pcpu(uint32_t pcpu_id, const vmx_memory_ops &mem_ops,
                                                  entry_observer observer = nullptr) noexcept;
                static hv_status close_native_pcpu(uint32_t pcpu_id) noexcept;
                static bool native_pcpu_active(uint32_t pcpu_id) noexcept;
                static bool invept_native_pcpu(uint32_t pcpu_id, uint64_t eptp) noexcept;
                static void bind_native_entry_area(syle::vp &hw, void *storage, size_t bytes) noexcept;

                static hv_status mmu_init(const host_ops &ops, const hv_caps &caps, uint16_t space_id,
                                          uint64_t &root_pa, uint64_t &root_token) noexcept {
                    return ept::registry::init(ops, caps, space_id, root_pa, root_token);
                }

                static hv_status mmu_destroy(uint64_t root_pa) noexcept {
                    return ept::registry::destroy(root_pa);
                }

                static hv_status mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size,
                                         mem_perm perm) noexcept {
                    return ept::registry::map(root_pa, gpa, hpa, size, perm);
                }

                static hv_status mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {
                    return ept::registry::unmap(root_pa, gpa, size);
                }

                static hv_status mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
                    return ept::registry::protect(root_pa, gpa, size, perm);
                }

                static hv_status mmu_flush(uint16_t space_id, uint64_t root_token) noexcept {
                    return ept::registry::flush(space_id, root_token);
                }

                static hv_status mmu_managed_acquire(uint32_t &out_slot) noexcept {
                    return ept::registry::managed_acquire(out_slot);
                }

                static hv_status mmu_managed_init(uint32_t slot, unsigned phys_addr_bits,
                                                  const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                                  uint64_t &out_root_pa, uint64_t &out_root_token) noexcept {
                    return ept::registry::managed_init(slot, phys_addr_bits, tables, ctrl, out_root_pa, out_root_token);
                }

                static hv_status mmu_managed_borrow(uint32_t slot, hv_mmu &out) noexcept {
                    return ept::registry::managed_borrow(slot, out);
                }

                static void mmu_managed_revoke(uint32_t slot) noexcept {
                    ept::registry::managed_revoke(slot);
                }

                static bool mmu_managed_can_edit(uint32_t slot) noexcept {
                    return ept::registry::managed_can_edit(slot);
                }

                static hv_mmu_rc mmu_managed_translate(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept {
                    return ept::registry::managed_translate(slot, gpa, out);
                }

                static uint64_t mmu_managed_root_token(uint32_t slot) noexcept {
                    return ept::registry::managed_root_token(slot);
                }

                static bool mmu_managed_accepts_vcpu(uint32_t slot) noexcept {
                    return ept::registry::managed_accepts_vcpu(slot);
                }

                static uint32_t mmu_managed_generation(uint32_t slot) noexcept {
                    return ept::registry::managed_generation(slot);
                }

                static hv_status mmu_managed_close(uint32_t slot) noexcept {
                    return ept::registry::managed_close(slot);
                }

                static hv_status mmu_managed_release(uint32_t slot) noexcept {
                    return ept::registry::managed_release(slot);
                }

                using stage2_space = ept::managed_space;

                static void cpu_set_host_ops(cpu_state &cpu, const host_ops &host) noexcept {
                    cpu.set_host(host);
                }

                static hv_status cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept {
                    return cpu.init(vcpu_id, root_token);
                }

                static hv_status cpu_destroy(cpu_state &cpu) noexcept {
                    return cpu.destroy();
                }

                static hv_status cpu_can_bind(const cpu_state &cpu, uint32_t pcpu_id) noexcept {
                    return cpu.can_bind(pcpu_id);
                }

                static hv_status cpu_bind(cpu_state &cpu, uint32_t pcpu_id) noexcept {
                    return cpu.bind(pcpu_id);
                }

                static hv_status cpu_migrate(cpu_state &cpu, uint32_t target, int32_t &owner) noexcept {
                    return cpu.migrate(target, owner);
                }

                static hv_status cpu_unbind(cpu_state &cpu) noexcept {
                    return cpu.unbind();
                }

                static hv_status cpu_unbind_for_destroy(cpu_state &cpu) noexcept {
                    return cpu.unbind_for_destroy();
                }

                static hv_status cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept {
                    return cpu.get_regs(out);
                }

                static hv_status cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept {
                    return cpu.set_regs(in);
                }

                static hv_status cpu_commit_scalar_pio(cpu_state &cpu, uint64_t next_rip, uint64_t rax) noexcept {
                    return cpu.commit_scalar_pio(next_rip, rax);
                }

                static hv_status cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept {
                    return cpu.get_sregs(out);
                }

                static hv_status cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept {
                    return cpu.set_sregs(in);
                }

                static hv_status cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept {
                    return cpu.get_msr(msr, val);
                }

                static hv_status cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept {
                    return cpu.set_msr(msr, val);
                }

                static hv_status cpu_get_xstate(cpu_state &cpu, hv_xstate &out) noexcept {
                    return cpu.get_xstate(out);
                }

                static hv_status cpu_set_xstate(cpu_state &cpu, const hv_xstate &in) noexcept {
                    return cpu.set_xstate(in);
                }

                static hv_status cpu_set_msr_swap_list(cpu_state &cpu, const hv_msr_swap_entry *entry_load,
                                                       size_t entry_count, const hv_msr_swap_entry *exit_store,
                                                       size_t exit_count) noexcept {
                    return cpu.set_msr_swap_list(entry_load, entry_count, exit_store, exit_count);
                }

                static hv_status cpu_nested_sync_l2_vmcs_ctx(cpu_state &cpu, uint64_t l2_exec_vmcs_pa,
                                                             const hv_nested_l2_ctx &ctx) noexcept {
                    return cpu.sync_l2_ctx(l2_exec_vmcs_pa, ctx);
                }

                static hv_status cpu_nested_get_l2_state(const cpu_state &cpu, hv_gprs &out_gprs, hv_sregs &out_sregs,
                                                         uint32_t *out_act, uint32_t *out_intr) noexcept {
                    return cpu.get_l2(out_gprs, out_sregs, out_act, out_intr);
                }

                static hv_status cpu_finish_nested_l2(cpu_state &cpu, const hv_exit &ex, void *state,
                                                      bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                                                      bool (*store)(void *, uint32_t, uint64_t) noexcept,
                                                      uint64_t (*current)(const void *) noexcept,
                                                      bool (*returned)(void *) noexcept) noexcept {
                    return cpu.reflect_l2(ex, state, peek, store, current, returned);
                }

                static hv_status cpu_nested_clear_l2_vmcs(cpu_state &cpu, uint64_t l2_exec_vmcs_pa) noexcept {
                    return cpu.clear_l2(l2_exec_vmcs_pa);
                }

                static hv_status cpu_nested_enter_l2(cpu_state &cpu, uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa,
                                                     bool shadowing, uint64_t shadow_pa) noexcept {
                    return cpu.enter_l2(l1_vmcs_gpa, l2_exec_vmcs_pa, shadowing, shadow_pa);
                }

                static hv_status cpu_nested_invalidate_ept(cpu_state &cpu) noexcept {
                    return cpu.invalidate_ept02();
                }

                static hv_status cpu_nested_drain_l2(cpu_state &cpu) noexcept {
                    return cpu.drain_l2();
                }

                static bool cpu_nested_l2_active(const cpu_state &cpu) noexcept {
                    return cpu.nested_l2_active();
                }

                static uint64_t cpu_vmcs_pa(const cpu_state &cpu) noexcept {
                    return cpu.physical_vmcs();
                }

                static bool cpu_on_bound_pcpu(const cpu_state &cpu) noexcept {
                    return cpu.on_bound_core();
                }

                static bool cpu_is_quarantined(const cpu_state &cpu) noexcept {
                    return cpu.quarantined();
                }

                static void cpu_set_native_ctx(cpu_state &cpu, void *native) noexcept {
                    cpu.bind_native_context(native);
                }

                static void cpu_set_native_gpr(cpu_state &cpu, uint64_t *gpr) noexcept {
                    cpu.bind_native_gprs(gpr);
                }

                static void cpu_set_native_resume(cpu_state &cpu, uint32_t *resume) noexcept {
                    cpu.bind_native_resume(resume);
                }

                static bool owns_vmcs_page(uint64_t vmcs_pa) noexcept;

                static hv_status cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept {
                    return cpu.set_controls(ctrl);
                }

                static hv_status cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept {
                    return cpu.inject_event(ev);
                }

                static hv_status cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept {
                    return cpu.request_irq_window(enable);
                }

                static hv_status cpu_set_tpr_threshold(cpu_state &cpu, uint8_t threshold) noexcept {
                    return cpu.set_tpr_threshold(threshold);
                }

                static hv_status cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept {
                    return cpu.run(out_exit);
                }

                static hv_status cpu_run_with_enter(cpu_state &cpu, hv_exit &out_exit,
                                                    bool (*enter_override)(void *)) noexcept {
                    return cpu.run_with_enter(out_exit, enter_override);
                }

                /* Nested VMX facade for machine assembly (keeps nested headers private to hv/vmx). */
                // Opaque typed scoped borrow for the resident machine adapter.
                // Valid until the syle::vp is cleared / destroyed; never a VMCS12 allocation.
                using nested_op = vp::logical_op;
                using nested_exec_status = vp::logical_status;
                using nested_plat = vp::nested_ctx::platform;

                class nested_handle final {
                    public:
                        constexpr nested_handle() noexcept = default;

                        constexpr explicit operator bool() const noexcept {
                            return _owner != nullptr;
                        }

                        constexpr bool operator==(const nested_handle &) const noexcept = default;

                        [[nodiscard]] void *sink_context() const noexcept {
                            return _owner;
                        }

                    private:
                        friend struct backend;
                        friend struct nested_test_facade;

                        constexpr explicit nested_handle(vp *owner) noexcept : _owner(owner) {}

                        vp *_owner{};
                };

                static nested_handle attach_nested(syle::vp &hw, const nested_plat *services = nullptr) noexcept;
                static bool recover_nested_entry(nested_handle handle, syle::vp *hw, const hv_exit &ex) noexcept;
                static void quiesce_nested(nested_handle handle, bool drained_l2) noexcept;
                static bool read_nested_msr(void *sink_ctx, uint32_t msr, uint64_t &val) noexcept;
                static constexpr uint32_t kDefaultNestedTimerShift = 4u;
                static bool nested_capability_msr(uint32_t msr, bool extended_profile, bool vmx_timer_enabled,
                                                  uint64_t &val) noexcept;
        };

        static_assert(detail::hv_backend<backend>, "vmx::backend must satisfy detail::hv_backend");
        static_assert(detail::has_managed_stage2<backend>, "vmx::backend must satisfy detail::has_managed_stage2");
        static_assert(detail::has_cpu_xstate<backend>, "vmx::backend must satisfy detail::has_cpu_xstate");
        static_assert(detail::has_cpu_msr_swap_list<backend>,
                      "vmx::backend must satisfy detail::has_cpu_msr_swap_list");
        static_assert(detail::has_cpu_can_bind<backend>, "vmx::backend must satisfy detail::has_cpu_can_bind");
        static_assert(detail::has_cpu_nested_boundary<backend>,
                      "vmx::backend must satisfy detail::has_cpu_nested_boundary");
        static_assert(detail::has_cpu_vmcs_pa<backend>, "vmx::backend must satisfy detail::has_cpu_vmcs_pa");
        static_assert(detail::has_cpu_on_bound_pcpu<backend>,
                      "vmx::backend must satisfy detail::has_cpu_on_bound_pcpu");
        static_assert(sizeof(detail::vp_impl<backend>) <= detail::kDomainVpBackingBytes &&
                          alignof(detail::vp_impl<backend>) <= detail::kDomainVpBackingAlign,
                      "vp_impl<vmx::backend> must fit the fixed domain VP backing");

    }  // namespace vmx

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
