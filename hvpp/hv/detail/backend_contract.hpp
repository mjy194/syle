#pragma once

#include <concepts>

#include <hv/hv_types.hpp>
#include "../mmu.hpp"

namespace syle { struct hv_nested_l2_config; }

namespace syle::detail {

    // A legacy backend can project the neutral registers without depending
    // on the VMX entry-state layout. The returned references borrow cfg.
    struct nested_l2_register_view {
            const hv_gprs &gprs;
            const hv_sregs &sregs;
    };
    [[nodiscard]] nested_l2_register_view nested_l2_registers(const hv_nested_l2_config &cfg) noexcept;

    /* Compile-time contract satisfied by concrete hardware backends (vmx::backend, svm::backend, mocks). */
    template <typename B>
    concept hv_backend = requires(typename B::cpu_state &cpu, const host_ops &host_cfg, const hv_caps &ro_caps,
                                  uint64_t &root_pa, uint64_t &root_token, const hv_gprs &gprs, hv_gprs &out_gprs,
                                  const hv_sregs &sregs, hv_sregs &out_sregs, uint64_t &msr_val,
                                  const hv_cpu_controls &ctrl, const hv_event &ev, hv_exit &ex, hv_caps &caps) {
        { B::vendor } -> std::convertible_to<hv_vendor>;

        /* 1. Physical CPU enablement & probe */
        { B::probe(caps) } noexcept -> std::same_as<hv_status>;
        { B::enable_pcpu(uint32_t{}) } noexcept -> std::same_as<hv_status>;
        { B::disable_pcpu(uint32_t{}) } noexcept -> std::same_as<hv_status>;

        /* 2. Stage-2 MMU bound to this CPU virtualization architecture (EPT / NPT) */
        { B::mmu_init(host_cfg, ro_caps, uint16_t{}, root_pa, root_token) } noexcept -> std::same_as<hv_status>;
        { B::mmu_destroy(uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_map(uint64_t{}, uint64_t{}, uint64_t{}, uint64_t{}, mem_perm{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_unmap(uint64_t{}, uint64_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_protect(uint64_t{}, uint64_t{}, uint64_t{}, mem_perm{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_flush(uint16_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;

        /* 3. Per-vCPU hardware context (VMCS / VMCB + private nested state) */
        { B::cpu_init(cpu, uint32_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_destroy(cpu) } noexcept -> std::same_as<hv_status>;
        { B::cpu_bind(cpu, uint32_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_unbind(cpu) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_regs(cpu, out_gprs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_regs(cpu, gprs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_sregs(cpu, out_sregs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_sregs(cpu, sregs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_msr(cpu, uint32_t{}, msr_val) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_msr(cpu, uint32_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_controls(cpu, ctrl) } noexcept -> std::same_as<hv_status>;
        { B::cpu_inject_event(cpu, ev) } noexcept -> std::same_as<hv_status>;
        { B::cpu_request_irq_window(cpu, bool{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_run(cpu, ex) } noexcept -> std::same_as<hv_status>;
    };

    // HVM supplies fixed aligned storage; each backend proves its implementation fits.
    inline constexpr size_t kHvmCpuBackingBytes = 2048u;
    inline constexpr size_t kHvmCpuBackingAlign = 64u;

    /* Internal Stage-2 MMU dispatch table owned by value per hv and hvmem instance. */
    struct mmu_dispatch {
            hv_status (*init)(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                              uint64_t &root_token) noexcept {};
            hv_status (*destroy)(uint64_t root_pa) noexcept {};
            hv_status (*map)(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*unmap)(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {};
            hv_status (*protect)(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*flush)(uint16_t space_id, uint64_t root_token) noexcept {};

            hv_status (*managed_acquire)(uint32_t &out_slot) noexcept {};
            hv_status (*managed_init)(uint32_t slot, unsigned phys_addr_bits, const stage2_table_ops &tables,
                                      const stage2_control_ops &ctrl, uint64_t &out_root_pa,
                                      uint64_t &out_root_token) noexcept {};
            hv_status (*managed_borrow)(uint32_t slot, hv_mmu &out) noexcept {};
            void (*managed_revoke)(uint32_t slot) noexcept {};
            bool (*managed_can_edit)(uint32_t slot) noexcept {};
            hv_mmu_rc (*managed_translate)(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept {};
            uint64_t (*managed_root_token)(uint32_t slot) noexcept {};
            bool (*managed_accepts_vcpu)(uint32_t slot) noexcept {};
            hv_status (*managed_close)(uint32_t slot) noexcept {};
            hv_status (*managed_release)(uint32_t slot) noexcept {};
    };

}  // namespace syle::detail
