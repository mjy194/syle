#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include "../abi/backend_ops.hpp"
#include "../detail/hv_backend.hpp"
#include "../hv.hpp"
#include "ept.hpp"

namespace syle {

    /* Static Intel VT-x backend descriptor (constinit, zero heap/RTTI). */
    [[nodiscard]] const abi::hv_backend_ops &vmx_backend_ops() noexcept;

    /* Wrap an existing Intel EPT instance in the vendor-neutral hv::mmu view. */
    [[nodiscard]] hv::mmu make_ept_mmu(vmx::ept &tables) noexcept;

    namespace vmx {

        /* Concrete Intel VT-x + EPT backend satisfying detail::hv_backend. */
        struct backend {
                static constexpr hv_vendor vendor = hv_vendor::intel_vmx;

                struct cpu_state {
                        uint32_t vcpu_id{};
                        int32_t pcpu_id{-1};
                        uint64_t eptp{};
                        uint64_t vmcs_pa{};
                        hv_gprs gprs{};
                        hv_sregs sregs{};
                        hv_cpu_controls controls{};
                        hv_event pending_event{};
                        bool has_pending_event{};
                        bool irq_window{};
                        uint64_t msr_star{};
                        uint64_t msr_lstar{};
                        uint64_t msr_cstar{};
                        uint64_t msr_sfmask{};
                        uint64_t msr_pat{};
                        uint64_t msr_apic_base{};
                        void *nested_ctx{};
                };

                static hv_status probe(hv_caps &caps) noexcept;
                static hv_status enable_pcpu(uint32_t pcpu_id) noexcept;
                static hv_status disable_pcpu(uint32_t pcpu_id) noexcept;

                static hv_status mmu_init(uint16_t space_id, uint64_t &root_pa, uint64_t &root_token) noexcept;
                static hv_status mmu_destroy(uint64_t root_pa) noexcept;
                static hv_status mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size,
                                         mem_perm perm) noexcept;
                static hv_status mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept;
                static hv_status mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept;
                static hv_status mmu_flush(uint16_t space_id, uint64_t root_token) noexcept;

                static hv_status cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept;
                static void cpu_destroy(cpu_state &cpu) noexcept;
                static hv_status cpu_bind(cpu_state &cpu, uint32_t pcpu_id) noexcept;
                static hv_status cpu_unbind(cpu_state &cpu) noexcept;
                static hv_status cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept;
                static hv_status cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept;
                static hv_status cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept;
                static hv_status cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept;
                static hv_status cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept;
                static hv_status cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept;
                static hv_status cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept;
                static hv_status cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept;
                static hv_status cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept;
                static hv_status cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept;
        };

        static_assert(detail::hv_backend<backend>, "vmx::backend must satisfy detail::hv_backend");

    }  // namespace vmx

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
