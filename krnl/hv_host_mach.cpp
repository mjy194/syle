#include "hv_host_runtime.hpp"

#ifdef SYLE_KERNEL
#include "hv_host_lifetime.hpp"
#include "../hvpp/hv/vmx/vmx_backend.hpp"
#include "../include/krnl/cpu.hpp"
#include "../include/krnl/page.hpp"
extern "C" {
#include "../include/syle/host_context.h"
#include "devices/virtio_blk/ata_pio.h"
}

#include <cstddef>
#include <new>

namespace syle::mach {

#ifdef SYLE_KERNEL
    namespace detail_rt {
        static_assert(umach_kernel_runtime::kEntryCtxBytes >= syle::vmx::backend::kNativeEntryCtxBytes,
                      "kEntryCtxBytes too small for VMX native entry context");

        constinit umach g_umach{};
        constinit vmm *g_vmm{};
        constinit umach_kernel_runtime g_rt{};
        static_assert(kMaxRuntimeVcpus <= domain::kMaxCpus);
        alignas(domain) constinit std::byte g_domain_storage[sizeof(domain)]{};
        constinit domain *g_domain{};

        namespace {
            uint64_t krnl_sg_alloc_page(void *) {
                const uint64_t pa = krnl::mem::ref().alloc();
                if (!pa)
                    return 0;
                void *va = krnl::mem::ref().view(pa).get();
                if (!va) {
                    (void)krnl::mem::ref().release(pa);
                    return 0;
                }
                zero_page(va);
                return pa;
            }

            bool krnl_sg_free_page(void *, uint64_t pa) {
                return !pa || krnl::mem::ref().release(pa);
            }

            void *krnl_sg_phys_to_virt(void *, uint64_t pa) {
                return krnl::mem::ref().view(pa).get();
            }

            bool krnl_sg_page_rw_wb(void *, uint64_t pa) {
                return krnl::page::ref().is_wb(krnl::mem::hpa{pa});
            }

            constexpr ::vmx_memory_ops kKernelVmxMemoryOps{
                nullptr, krnl_sg_alloc_page, krnl_sg_free_page, krnl_sg_phys_to_virt, krnl_sg_page_rw_wb,
            };
        }  // namespace

        bool krnl_hv_pcpu_active(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::native_pcpu_active(pcpu_id);
        }

        bool krnl_hv_pcpu_open(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::open_native_pcpu(pcpu_id, kKernelVmxMemoryOps) == hv_status::ok;
        }

        bool krnl_hv_pcpu_close(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::close_native_pcpu(pcpu_id) == hv_status::ok;
        }

        bool krnl_hv_pcpu_invept(uint32_t pcpu_id, uint64_t eptp) noexcept {
            return syle::vmx::backend::invept_native_pcpu(pcpu_id, eptp);
        }
    }  // namespace detail_rt
#endif

    namespace {
#ifndef SYLE_KERNEL
        constinit umach g_umach{};
        constinit vmm *g_vmm{};
#else
        using detail_rt::g_domain;
        using detail_rt::g_domain_storage;
        using detail_rt::g_rt;
        using detail_rt::g_umach;
        using detail_rt::g_vmm;
#endif
        constinit bool g_installed{};

#ifdef SYLE_KERNEL
#ifdef SYLE_UEFI_ROM_EMBEDDED
        extern "C" {
            extern const uint8_t firmware_probe_start[];
            extern const uint8_t firmware_probe_end[];
            extern const uint8_t firmware_vars_start[];
            extern const uint8_t firmware_vars_end[];
        }
#endif

        bool ensure_stage2_attached() noexcept {
            if (!g_vmm)
                return false;
            if (!g_vmm->arch().is_ready()) {
                host_ops hops{};
                hops.pages = {nullptr, detail_rt::krnl_host_alloc_page, detail_rt::krnl_host_free_page,
                              detail_rt::krnl_host_try_free_page};
                hops.clock = {nullptr, detail_rt::krnl_host_now_ns, detail_rt::krnl_host_tsc_khz};
                hops.smp = {nullptr,
                            detail_rt::krnl_current_pcpu,
                            detail_rt::krnl_pcpu_count,
                            detail_rt::krnl_broadcast_invept,
                            detail_rt::krnl_kick_pcpu,
                            detail_rt::krnl_call_on_pcpu,
                            detail_rt::krnl_is_call_retired};
                hops.has_iommu = detail_rt::krnl_host_has_iommu();
                if (g_vmm->init_hv_backend<syle::vmx::backend>(hops) != hv_status::ok)
                    return false;
                (void)g_vmm->dev().bind_backend(detail_rt::krnl_dev_backend_ops(), nullptr);
                detail_rt::krnl_scan_and_register_pci();
            }
            if (!g_rt.mem_backend_bound) {
                if (!g_vmm->mem().bind_backend(detail_rt::krnl_mem_backend_ops(), nullptr))
                    return false;
                g_rt.mem_backend_bound = true;
            }
            if (g_vmm->memory())
                return true;

            auto release_held_stage2 = [&]() noexcept -> bool {
                if (!g_rt.slat_held)
                    return true;
                if (!g_domain || g_domain->close() != hv_status::ok)
                    return false;
                g_rt.slat_held = false;
                g_rt.slat_ready = false;
                return true;
            };

            if (g_rt.slat_held && !release_held_stage2())
                return false;
            if (!g_domain)
                g_domain = ::new (g_domain_storage) domain();
            hv_cpu_controls ctrl{};
            ctrl.intercept_io = true;
            ctrl.intercept_hlt = true;
            ctrl.intercept_cpuid = true;
            ctrl.intercept_msr = true;
            ctrl.enable_nested = g_rt.nested_mode;
            if (g_vmm->arch().create_domain(*g_domain, ctrl) != hv_status::ok)
                return false;
            g_rt.slat_held = true;
            if (g_domain->init_slat(detail_rt::detect_phys_addr_bits(), g_rt.ept.tables(),
                                   detail_rt::krnl_stage2_control_ops(), g_vmm->mem().policy(1u)) != hv_status::ok) {
                (void)release_held_stage2();
                return false;
            }
            memory_binding_hooks hooks{};
            hooks.tag = &g_umach;
            hooks.context = &g_rt;
            hooks.on_unbind = detail_rt::krnl_mem_on_unbind;
            hooks.on_destroy = detail_rt::krnl_mem_on_destroy;
            hooks.domain = g_domain;
            if (!g_vmm->attach_memory({}, &g_umach, &detail_rt::krnl_mem_service(), hooks, &g_rt.mem_provider)) {
                (void)release_held_stage2();
                return false;
            }
            g_rt.slat_ready = true;
            return true;
        }

        bool init_reset_frame(vp &hw, uint8_t (&frame)[detail_rt::umach_kernel_runtime::kEntryCtxBytes]) noexcept {
            syle::vmx::backend::bind_native_entry_area(hw, frame, sizeof(frame));
            hv_sregs sregs{};
            sregs.cs = {UINT64_C(0xffff0000), 0xffffu, 0xf000u, 0x009bu};
            sregs.ds = {0u, 0xffffu, 0u, 0x0093u};
            sregs.es = {0u, 0xffffu, 0u, 0x0093u};
            sregs.fs = {0u, 0xffffu, 0u, 0x0093u};
            sregs.gs = {0u, 0xffffu, 0u, 0x0093u};
            sregs.ss = {0u, 0xffffu, 0u, 0x0093u};
            sregs.tr = {0u, 0xffffu, 0u, 0x008bu};
            sregs.ldtr = {0u, 0xffffu, 0u, 0x0082u};
            sregs.gdt_limit = 0xffffu;
            sregs.idt_limit = 0xffffu;
            sregs.cr0 = UINT64_C(0x60000030);
            sregs.cr4 = UINT64_C(0x00002000);
            sregs.dr7 = UINT64_C(0x00000400);
            if (hw.set_sregs(sregs) != hv_status::ok)
                return false;

            hv_gprs gprs{};
            gprs.rip = UINT64_C(0xfff0);
            gprs.rflags = UINT64_C(0x2);
            return hw.set_regs(gprs) == hv_status::ok;
        }

        bool init_vcpu_reset_state(uint32_t vcpu_id, vp &hw) noexcept {
            return vcpu_id < detail_rt::kMaxRuntimeVcpus && init_reset_frame(hw, g_rt.entry_ctxs[vcpu_id]);
        }

#ifdef SYLE_DOMAIN_PROBE
#include "domain-probe.inc"
#endif

#ifdef SYLE_HOST_SMP
        constinit detail_rt::resident_round<vm::parallel_round> g_round{};

        bool drain_steps() noexcept {
            __atomic_store_n(&g_rt.par_stop, 1u, __ATOMIC_RELEASE);
            if (!g_round.drain(detail_rt::krnl_drain_all_aps))
                return false;
            g_rt.running = false;
            return true;
        }
#endif

        bool krnl_bridge_release_all(void *) noexcept {
            if (!g_vmm)
                return true;
#ifdef SYLE_HOST_SMP
            if (!drain_steps())
                return false;
#endif
            /* hv-design.md §5.1 strict phase boundaries:
             * Phase 1: quiesce & revoke PCI/DMA (must fully clear before touching vCPUs/slat). */
            if (!detail_rt::krnl_revoke_guest_pci_devices(1u))
                return false;
#ifdef SYLE_DOMAIN_PROBE
            if (!probe::finish()) return false;
#endif

            /* Phase 2: destroy all vCPUs, then all hwcpus (must fully clear before bus/RAM/slat). */
            while (g_rt.vcpu_count > 0u) {
                const uint32_t id = g_rt.vcpu_count - 1u;
                if (!g_vmm->destroy_cpu(id))
                    return false;
                --g_rt.vcpu_count;
            }
            while (g_rt.hwcpu_count > 0u && g_domain) {
                const uint32_t id = g_rt.hwcpu_count - 1u;
                auto *hw = g_domain->get_vp(id);
                if (!hw)
                    return false;
                if (hw->nested_l2_active() && hw->drain_nested_l2() != hv_status::ok)
                    return false;
#ifdef SYLE_NESTED_VMX
                if (!detail_rt::krnl_nested_clear_vcpu_l2_vmcs(id, *hw))
                    return false;
#endif
                if (g_domain->destroy_vp(id) != hv_status::ok)
                    return false;
                --g_rt.hwcpu_count;
            }
            if (g_rt.hwcpu_count != 0u)
                return false;

            /* Phase 3: close virtual bus devices, unmap Guest RAM, destroy slat, then free RAM grants. */
            bool ok = true;
            if (g_rt.uart_registered || g_rt.fw_stubs_registered || g_rt.pc_fw_registered || g_rt.fw_cfg_registered ||
                g_rt.virtio_disk_registered || g_rt.pci_cfg_registered || g_rt.display_mmio_registered) {
                // Retire the firmware's own PIO/MMIO receipts before the bus drops
                // its routes. Otherwise reset() refuses and the next CREATE fails.
                if (g_rt.pc_fw_registered)
                    g_rt.pc_fw.unregister_from(g_vmm->bus_devs());
                if (g_vmm->bus_devs().try_close_all()) {
                    g_rt.uart_registered = false;
                    g_rt.fw_stubs_registered = false;
                    g_rt.pc_fw_registered = false;
                    g_rt.pc_fw.reset();
                    g_rt.fw_cfg_registered = false;
                    g_rt.fw_cfg_selector = 0u;
                    g_rt.fw_cfg_cursor = 0u;
                    g_rt.fw_cfg_dma_hi = 0u;
                    g_rt.virtio_disk_registered = false;
                    g_rt.virtio_pio_mapped = false;
                    g_rt.virtio_pio_base = 0xc000u;
                    g_rt.pci_cfg_registered = false;
                    g_rt.display_mmio_registered = false;
                } else {
                    ok = false;
                }
            }
            g_rt.uart_staged = {};
            g_rt.uart_stage_active = false;
            g_rt.pci_cfg_addr_staged = 0u;
            g_rt.pci_cfg_addr_stage_active = false;
            for (auto &p : g_rt.pending_pio)
                p = {};
            g_rt.current_step_vcpu = 0u;
            g_rt.full_pc_acpi = false;
            g_rt.fw_cfg_acpi_ready = false;
            g_rt.fw_cfg_smp_ready = false;
            g_rt.fw_cfg_acpi_tables_size = 0u;
            g_rt.fw_cfg_smp_tables_size = 0u;
            g_rt.perf = {};
            if (g_rt.ramfb_active) {
                detail_rt::krnl_display_clear_host();
                g_rt.ramfb_active = false;
                g_rt.ramfb_addr = 0u;
                g_rt.last_ramfb_present_ns = 0u;
            }
            if (!host_block_close(&g_rt.boot_store))
                ok = false;

            bool mem_closed = true;
            if (auto *mem = g_vmm->memory()) {
                if (mem->failed()) {
                    if (mem->try_close()) {
                        g_rt.vars_mapped = false;
                        g_rt.fw_mapped = false;
                        g_rt.high_mapped = false;
                        g_rt.low_mapped = false;
                    } else {
                        ok = false;
                        mem_closed = false;
                    }
                } else {
                    if (g_rt.vars_mapped) {
                        if (mem->unmap(g_rt.vars_gpa))
                            g_rt.vars_mapped = false;
                        else
                            ok = false;
                    }
                    if (g_rt.fw_mapped) {
                        if (mem->unmap(g_rt.fw_gpa))
                            g_rt.fw_mapped = false;
                        else
                            ok = false;
                    }
                    if (g_rt.high_mapped) {
                        if (mem->unmap(UINT64_C(0x100000000)))
                            g_rt.high_mapped = false;
                        else
                            ok = false;
                    }
                    if (g_rt.low_mapped) {
                        if (mem->unmap(0u))
                            g_rt.low_mapped = false;
                        else
                            ok = false;
                    }
                    if (!g_rt.vars_mapped && !g_rt.fw_mapped && !g_rt.high_mapped && !g_rt.low_mapped &&
                        !mem->closed()) {
                        if (!mem->try_close())
                            ok = false;
                    }
                    mem_closed = mem->closed();
                }
            }
            if (mem_closed && !g_rt.vars_mapped && !g_rt.fw_mapped && !g_rt.high_mapped && !g_rt.low_mapped) {
                bool detached = true;
                if (g_vmm->memory()) {
                    detached = g_vmm->detach_memory(&g_umach);
                    if (detached)
                        g_rt.slat_ready = false;
                    else
                        ok = false;
                }
                if (detached && (g_rt.slat_held || g_rt.slat_ready)) {
                    if (g_domain && g_domain->close() == hv_status::ok) {
                        g_rt.slat_held = false;
                        g_rt.slat_ready = false;
                    } else {
                        ok = false;
                    }
                }
            }
            if (!g_rt.slat_held && !g_rt.slat_ready) {
                if (!g_rt.vars_mapped && g_rt.vars_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.vars_grant);
                if (!g_rt.fw_mapped && g_rt.fw_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.fw_grant);
                if (!g_rt.high_mapped && g_rt.high_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.high_grant);
                if (!g_rt.low_mapped && g_rt.low_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.low_grant);
                /* Always reap & verify per-VM quarantined RAM grants on single-VM REAP/DESTROY retry. */
                if (!g_vmm->mem().reap(1u) || g_vmm->mem().has_retained(1u) || g_rt.vars_grant.id != 0 ||
                    g_rt.fw_grant.id != 0 || g_rt.high_grant.id != 0 || g_rt.low_grant.id != 0)
                    ok = false;
            }
#ifdef SYLE_NESTED_VMX
            if (!detail_rt::krnl_nested_release_all_l2_vmcs())
                ok = false;
#endif
            if (ok) {
                const uint64_t pages_after = krnl::mem::ref().allocated();
                if (g_rt.pages_baseline_valid) {
                    log_text("FMG.RELEASE generation=");
                    log_hex(g_rt.generation);
                    log_text(" pages_baseline=");
                    log_hex(g_rt.pages_baseline);
                    log_text(" pages_after=");
                    log_hex(pages_after);
                    log_text(" vmx_active=");
                    log_hex(g_rt.running ? 1u : 0u);
                    log_text(" vmxon=");
                    log_hex(g_rt.vcpu_count);
                    log_text(" vmcs=");
                    log_hex(g_rt.hwcpu_count);
                    log_text(" ept_released=");
                    log_hex((!g_rt.slat_held && !g_rt.slat_ready) ? 1u : 0u);
                    log_text(" adapter_revoked=");
                    log_hex((!g_rt.virtio_disk_registered && !g_rt.pc_fw_registered) ? 1u : 0u);
                    g_rt.pages_baseline_valid = false;
                }
                g_rt.vars_gpa = 0;
                g_rt.fw_gpa = 0;
                g_rt.nested_mode = false;
                g_rt.running = false;
                for (uint32_t i = 0u; i < devmgr::kMaxGuestSlots; ++i)
                    g_rt.pt_stopped_states[i] = {};
                g_rt.pt_stopped_count = 0u;
                g_rt.pt_revoked_on_stop = false;
            }
            return ok;
        }

        bool krnl_bridge_assemble(void *, uint64_t bytes, uint32_t vcpus, acpi mode) noexcept {
            if (!g_vmm || vcpus == 0u || vcpus > detail_rt::kMaxRuntimeVcpus)
                return false;
            g_rt.pages_baseline = krnl::mem::ref().allocated();
            g_rt.pages_baseline_valid = true;
            ++g_rt.generation;
            if (!ensure_stage2_attached())
                return false;
            auto *mem = g_vmm->memory();
            if (!mem || !g_domain || g_vmm->owner_domain() != g_domain)
                return false;

            const uint64_t low_bytes = (bytes > detail_rt::kLowRamLimitBytes) ? detail_rt::kLowRamLimitBytes : bytes;
            const uint64_t high_bytes =
                (bytes > detail_rt::kLowRamLimitBytes) ? (bytes - detail_rt::kLowRamLimitBytes) : 0u;

            if (!g_vmm->mem().alloc(1u, low_bytes, 0u, g_rt.low_grant))
                return false;
            if (!g_vmm->mem().authorize(1u, g_rt.low_grant, 0u, machine::kPermRwx, machine::kMemTypeWb) ||
                !mem->map_ram(0u, g_rt.low_grant.ext, machine::kPermRwx, machine::kMemTypeWb, true)) {
                if (mem->failed())
                    g_rt.low_mapped = true;
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            g_rt.low_mapped = true;

            if (high_bytes > 0u) {
                if (!g_vmm->mem().alloc(1u, high_bytes, 0u, g_rt.high_grant)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                if (!g_vmm->mem().authorize(1u, g_rt.high_grant, UINT64_C(0x100000000), machine::kPermRwx,
                                            machine::kMemTypeWb) ||
                    !mem->map_ram(UINT64_C(0x100000000), g_rt.high_grant.ext, machine::kPermRwx, machine::kMemTypeWb,
                                  true)) {
                    if (mem->failed())
                        g_rt.high_mapped = true;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.high_mapped = true;
            }

#ifdef SYLE_UEFI_ROM_EMBEDDED
            const size_t fw_sz = static_cast<size_t>(firmware_probe_end - firmware_probe_start);
            if (fw_sz > 0 && (fw_sz & 4095u) == 0 && fw_sz <= UINT64_C(0x100000000)) {
                const uint64_t fw_gpa = UINT64_C(0x100000000) - static_cast<uint64_t>(fw_sz);
                if (!g_vmm->mem().alloc(1u, static_cast<uint64_t>(fw_sz), 0u, g_rt.fw_grant)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                const size_t fw_pages = fw_sz / 4096u;
                for (size_t i = 0; i < fw_pages; ++i) {
                    void *va = krnl::mem::ref().view(g_rt.fw_grant.ext.pages[i]).get();
                    if (!va) {
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    detail_rt::copy_bytes(va, firmware_probe_start + i * 4096u, 4096u);
                }
                if (!g_vmm->mem().authorize(1u, g_rt.fw_grant, fw_gpa, machine::kPermRx, machine::kMemTypeWb) ||
                    !mem->map_ram(fw_gpa, g_rt.fw_grant.ext, machine::kPermRx, machine::kMemTypeWb, false)) {
                    if (mem->failed())
                        g_rt.fw_mapped = true;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_gpa = fw_gpa;
                g_rt.fw_mapped = true;

                const size_t vars_sz = static_cast<size_t>(firmware_vars_end - firmware_vars_start);
                if (vars_sz > 0 && (vars_sz & 4095u) == 0 && vars_sz <= fw_gpa) {
                    const uint64_t vars_gpa = fw_gpa - static_cast<uint64_t>(vars_sz);
                    if (!g_vmm->mem().alloc(1u, static_cast<uint64_t>(vars_sz), 0u, g_rt.vars_grant)) {
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    const size_t vars_pages = vars_sz / 4096u;
                    for (size_t i = 0; i < vars_pages; ++i) {
                        void *va = krnl::mem::ref().view(g_rt.vars_grant.ext.pages[i]).get();
                        if (!va) {
                            (void)krnl_bridge_release_all(nullptr);
                            return false;
                        }
                        detail_rt::copy_bytes(va, firmware_vars_start + i * 4096u, 4096u);
                    }
                    if (!g_vmm->mem().authorize(1u, g_rt.vars_grant, vars_gpa, machine::kPermRwx, machine::kMemTypeWb) ||
                        !mem->map_ram(vars_gpa, g_rt.vars_grant.ext, machine::kPermRwx, machine::kMemTypeWb, false)) {
                        if (mem->failed())
                            g_rt.vars_mapped = true;
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    g_rt.vars_gpa = vars_gpa;
                    g_rt.vars_mapped = true;
                }
            }
#endif

            if (!mem->pub()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }

            linux_uart_init(&g_rt.uart);
            g_rt.uart.lcr = 3u; /* default 8N1 so early AP/firmware TX before LCR init succeeds */
            g_rt.uart_staged = {};
            g_rt.uart_stage_active = false;
            g_rt.pci_cfg_addr_staged = 0u;
            g_rt.pci_cfg_addr_stage_active = false;
            if (!g_vmm->bus_devs().register_pio(0x3f8u, 8u, &g_rt.uart, &detail_rt::krnl_uart_ops())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            g_rt.uart_registered = true;
            if (!syle::vm_devices::register_firmware_stubs(g_vmm->bus_devs())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            g_rt.fw_stubs_registered = true;
            if (g_rt.fw_mapped && g_rt.fw_gpa != 0u &&
                !syle::vm_devices::register_rom_write_ignore(g_vmm->bus_devs(), g_rt.fw_gpa,
                                                             UINT64_C(0x100000000) - g_rt.fw_gpa)) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            auto krnl_ioapic_deliver = [](void *, uint32_t pin, uint32_t dest_apic, bool logical, uint8_t vec,
                                          bool level) noexcept {
                ++g_rt.perf.irq_ioapic;
                if (pin == 5u)
                    ++g_rt.perf.disk_irq_attempts;
                g_rt.perf.irq_last_pin = pin;
                g_rt.perf.irq_last_vec = vec;
                g_rt.perf.irq_last_dest = dest_apic;
                g_rt.perf.irq_last_low = g_rt.pc_fw.ioapic_last_low();
                g_rt.perf.irq_last_high = g_rt.pc_fw.ioapic_last_high();
                if (!g_vmm || g_rt.vcpu_count == 0u)
                    return;
                const auto mode = level ? vlapic::mode_fixed_level : vlapic::mode_fixed_edge;
                const bool lowest_prio = ((g_rt.pc_fw.ioapic_last_low() >> 8) & 7u) == 1u;
                const uint32_t dest8 = dest_apic & 0xffu;
                auto matches_dest = [&](const vcpu *vc, uint32_t target) noexcept -> bool {
                    if (!vc || !vc->apic())
                        return false;
                    if (!logical)
                        return dest8 == 0xffu || target == dest8;
                    const uint32_t ldr = (vc->apic()->ldr() >> 24) & 0xffu;
                    const uint32_t dfr_model = (vc->apic()->dfr() >> 28) & 0xfu;
                    if (dfr_model == 0xfu)
                        return (ldr & dest8) != 0u;
                    if (dfr_model == 0x0u)
                        return ((ldr >> 4) == (dest8 >> 4)) && (((ldr & 0xfu) & (dest8 & 0xfu)) != 0u);
                    return false;
                };
                bool delivered = false;
                if (lowest_prio) {
                    vcpu *best = nullptr;
                    uint8_t best_ppr = 0xffu;
                    for (uint32_t target = 0u; target < g_rt.vcpu_count; ++target) {
                        auto *vc = g_vmm->cpu(target);
                        if (!matches_dest(vc, target))
                            continue;
                        const uint8_t ppr = vc->apic()->ppr();
                        if (!best || ppr < best_ppr) {
                            best = vc;
                            best_ppr = ppr;
                        }
                    }
                    if (best)
                        delivered = best->apic()->inject(vec, mode);
                } else {
                    for (uint32_t target = 0u; target < g_rt.vcpu_count; ++target) {
                        auto *vc = g_vmm->cpu(target);
                        if (!matches_dest(vc, target))
                            continue;
                        if (vc->apic()->inject(vec, mode))
                            delivered = true;
                    }
                }
                if (!delivered && pin == 5u)
                    ++g_rt.perf.disk_irq_missed;
                if (!delivered)
                    ++g_rt.perf.irq_ioapic_fail;
            };
            g_rt.platform.cpu_count = vcpus;
            g_rt.pc_fw.init({.platform = g_rt.platform,
                             .low_ram_bytes = low_bytes,
                             .high_ram_bytes = high_bytes,
                             .vcpu_count = vcpus,
                             .clock_ctx = nullptr,
                             .now_ns = detail_rt::krnl_host_now_ns,
                             .irq_ctx = nullptr,
                             .ioapic_deliver = +krnl_ioapic_deliver});
            if (!g_rt.pc_fw.register_on(g_vmm->bus_devs())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            g_rt.pc_fw_registered = true;

            if (g_rt.boot_store.store.sectors == 0u) {
                if (SYLE_PLATFORM_BLOCK_TRANSPORT != HOST_BLOCK_NONE) {
                    (void)host_block_bind(&g_rt.boot_store);
                } else {
                    uint64_t ata_sectors = 0u;
                    if (syle_ata_probe_kvm_sectors(&ata_sectors)) {
                        const struct host_block_policy ata_pol = {
                            HOST_BLOCK_ATA, HOST_BLOCK_WHOLE, 0x28u, 0u, ata_sectors, 0u, 0u, 0u, 0u, true,
                        };
                        (void)host_block_bind_selected(&g_rt.boot_store, &ata_pol);
                    }
                }
            }
            bool virtio_ready = false;
            if (g_rt.boot_store.store.sectors > 0u && g_rt.boot_store.store.read && g_rt.boot_store.store.write &&
                g_rt.boot_store.store.flush) {
                const struct vro_block_ops blk_ops = {
                    g_rt.boot_store.store.ctx,
                    g_rt.boot_store.store.sectors,
                    g_rt.boot_store.store.read,
                    g_rt.boot_store.store.write,
                    g_rt.boot_store.store.flush,
                    g_rt.boot_store.store.batch ? g_rt.boot_store.store.batch->sectors : 0u,
                    g_rt.boot_store.store.batch ? g_rt.boot_store.store.batch->transfer : nullptr,
                    g_rt.boot_store.store.batch ? g_rt.boot_store.store.batch->bytes : nullptr,
                };
                if (!vrt_init_rw(&g_rt.virtio_disk, detail_rt::krnl_vrt_io_ops(), blk_ops)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                virtio_ready = true;
            } else if (g_rt.disk_bound && g_rt.disk_bytes && g_rt.disk_size >= 512u && (g_rt.disk_size % 512u) == 0u) {
                if (!vrt_init(&g_rt.virtio_disk, detail_rt::krnl_vrt_io_ops(), g_rt.disk_bytes, g_rt.disk_size)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                virtio_ready = true;
            }
            if (virtio_ready) {
                g_rt.virtio_disk.bar = 0xc000u;
                g_rt.virtio_disk.command = 0x5u;
                if (!g_rt.pci_cfg_registered) {
                    if (!g_vmm->bus_devs().register_pio(0xcf8u, 4u, &g_rt, &detail_rt::krnl_pci_cfg_ops()) ||
                        !g_vmm->bus_devs().register_pio(0xcfcu, 4u, &g_rt, &detail_rt::krnl_pci_cfg_data_ops())) {
                        (void)g_vmm->bus_devs().unregister_pio(0xcf8u, 4u, &g_rt);
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    g_rt.pci_cfg_registered = true;
                }
                g_rt.virtio_pio_base = 0xc000u;
                if (!g_vmm->bus_devs().register_pio(g_rt.virtio_pio_base, 64u, &g_rt.virtio_disk,
                                                    &detail_rt::krnl_virtio_blk_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.virtio_pio_mapped = true;
                g_rt.virtio_disk_registered = true;
            }

            g_rt.full_pc_acpi = (mode == acpi::full);
            g_rt.fw_cfg_acpi_ready = false;
            g_rt.fw_cfg_smp_ready = false;
            g_rt.fw_cfg_acpi_tables_size = 0u;
            g_rt.fw_cfg_smp_tables_size = 0u;
            g_rt.fw_cfg_cpu_count_le[0] = static_cast<uint8_t>(vcpus & 0xffu);
            g_rt.fw_cfg_cpu_count_le[1] = static_cast<uint8_t>((vcpus >> 8) & 0xffu);
            for (unsigned k = 0u; k < 8u; ++k)
                g_rt.fw_cfg_ram_size_le[k] = static_cast<uint8_t>((bytes >> (8u * k)) & 0xffu);
            if (g_rt.full_pc_acpi) {
                syle::vm_devices::acpi_table_layout layout{};
                if (!syle::vm_devices::acpi_builder::build_full_tables(g_rt.platform, g_rt.fw_cfg_acpi_tables,
                                                                       sizeof(g_rt.fw_cfg_acpi_tables), layout) ||
                    !syle::vm_devices::acpi_builder::build_loader(layout, g_rt.fw_cfg_acpi_loader,
                                                                  sizeof(g_rt.fw_cfg_acpi_loader)) ||
                    !syle::vm_devices::acpi_builder::build_directory(layout.total_bytes, g_rt.fw_cfg_acpi_dir,
                                                                     sizeof(g_rt.fw_cfg_acpi_dir))) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_acpi_tables_size = layout.total_bytes;
                g_rt.fw_cfg_acpi_ready = true;
            } else if (vcpus > 1u) {
                if (!detail_rt::build_minimal_smp_fwcfg(vcpus)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_smp_ready = true;
            }
            const bool has_fb = g_rt.display_bound && g_rt.framebuffer.valid == 1u && g_rt.framebuffer.base != 0u &&
                                g_rt.framebuffer.size != 0u;
            if (g_rt.full_pc_acpi || g_rt.fw_cfg_smp_ready || has_fb) {
                if (!g_vmm->bus_devs().register_pio(0x510u, 12u, &g_rt, &detail_rt::krnl_fwcfg_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_registered = true;
            }
            if (has_fb) {
                if (!g_vmm->bus_devs().register_mmio(UINT64_C(0xfd000000), g_rt.framebuffer.size, &g_rt.framebuffer,
                                                     &detail_rt::krnl_display_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.display_mmio_registered = true;
            }

            if (g_rt.tsc_khz == 0u)
                g_rt.tsc_khz = detail_rt::detect_tsc_khz();
            if (g_rt.tsc_origin == 0u)
                g_rt.tsc_origin = detail_rt::read_tsc();
            const vm_host_ops vm_ops{
                .clock = {nullptr, detail_rt::krnl_clock_sample, g_rt.tsc_origin, g_rt.tsc_khz, true},
                .guest_mem = {nullptr, detail_rt::krnl_guest_gva_read, detail_rt::krnl_guest_gva_write,
                              detail_rt::krnl_guest_gva_prepare_write},
            };
            if (!g_vmm->bind_vm_host_ops(vm_ops)) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            for (uint32_t i = 0; i < vcpus; ++i) {
                const auto created = g_domain->create_vp(i);
                auto *hw = g_domain->get_vp(i);
                if (hw)
                    g_rt.hwcpu_count = i + 1u;
                if (created != hv_status::ok || !hw || !init_vcpu_reset_state(i, *hw)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }

                auto *vc = g_vmm->create_cpu(i, *hw);
                if (!vc) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.vcpu_count = i + 1u;
#ifdef SYLE_NESTED_VMX
                if (g_rt.nested_mode && !detail_rt::krnl_nested_bind_vcpu(i, *vc)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
#endif
                if (i > 0u)
                    (void)vc->init(i, cpu_role::ap);
                if (auto *apic = vc->apic()) {
                    apic->bind_eoi(
                        +[](void *, uint32_t, uint8_t vec, bool) noexcept {
                            if (g_rt.pc_fw_registered)
                                g_rt.pc_fw.ioapic_eoi(vec);
                        },
                        nullptr);
                }
            }
            /* Assign PCI passthrough & VT-d LAST, mirroring §5.1 teardown (PCI/DMA -> vCPUs -> slat). */
            if (!detail_rt::krnl_assign_guest_pci_devices()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            return true;
        }

        bool krnl_bridge_quiesce(void *) noexcept {
            if (g_vmm)
                g_vmm->request_cpu_stop();
#ifdef SYLE_HOST_SMP
            if (!drain_steps())
                return false;
#else
            g_rt.running = false;
#endif
            if (g_vmm) {
                if (!g_vmm->cpu_stop_acknowledged())
                    return false;
                for (uint32_t i = 0; i < g_rt.vcpu_count; ++i) {
                    bool drained_l2 = false;
                    if (auto *vc = g_vmm->cpu(i); vc && vc->hw() && vc->hw()->nested_l2_active()) {
                        if (vc->hw()->drain_nested_l2() != hv_status::ok)
                            return false;
                        drained_l2 = true;
                    }
#ifdef SYLE_NESTED_VMX
                    detail_rt::krnl_nested_on_quiesce_vcpu(i, drained_l2);
#else
                    (void)drained_l2;
#endif
                }
            }
            detail_rt::krnl_snapshot_stopped_pci_devices();
            if (!detail_rt::krnl_revoke_guest_pci_devices(0u))
                return false;
            if (g_rt.pt_stopped_count > 0u)
                g_rt.pt_revoked_on_stop = true;
            return true;
        }

        bool krnl_bridge_flush(void *) noexcept {
            if (g_rt.running)
                return false;
            const bool disk_ok = !(g_rt.virtio_disk_registered && g_rt.virtio_disk.failed);
            detail_rt::krnl_display_present_ramfb();
            if (g_rt.uart_registered) {
                char buf[65]{};
                size_t n = 0u;
                uint8_t byte = 0u;
                while (linux_uart_drain(&g_rt.uart, &byte)) {
                    buf[n++] = static_cast<char>(byte);
                    if (n == 64u) {
                        buf[n] = '\0';
                        log_text(buf);
                        n = 0u;
                    }
                }
                if (n > 0u) {
                    buf[n] = '\0';
                    log_text(buf);
                }
            }
            if (!host_block_close(&g_rt.boot_store))
                return false;
            return disk_ok;
        }

        constinit umach::bridge g_krnl_bridge{
            &g_rt, krnl_bridge_quiesce, krnl_bridge_flush, krnl_bridge_release_all, krnl_bridge_assemble,
        };
#endif /* SYLE_KERNEL */

        struct console_queue {
                static constexpr size_t kRxCap = 16u;
                static constexpr size_t kTxCap = 64u;
                uint8_t rx[kRxCap]{};
                size_t rx_head{};
                size_t rx_count{};
                uint8_t tx[kTxCap]{};
                size_t tx_head{};
                size_t tx_count{};

                void reset() noexcept {
                    rx_head = 0;
                    rx_count = 0;
                    tx_head = 0;
                    tx_count = 0;
                }
        };

        constinit console_queue g_console{};

#ifdef SYLE_KERNEL
        struct host_ctx_guard {
                struct host_context saved{};
                bool active{false};

                host_ctx_guard() noexcept {
                    active = host_context_enter(&saved);
                }

                ~host_ctx_guard() noexcept {
                    if (active && !host_context_leave(&saved))
                        __builtin_trap();
                }

                host_ctx_guard(const host_ctx_guard &) = delete;
                host_ctx_guard &operator=(const host_ctx_guard &) = delete;
        };
#endif

        int umach_prepare(void *, uint64_t argument) {
            if (g_umach.faulted())
                return 1;
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            uint64_t profile = argument;
            uint32_t vcpus = 1u;
#ifdef SYLE_GUEST_VCPUS
            vcpus = SYLE_GUEST_VCPUS;
#endif
#ifdef SYLE_RUNTIME_SMP
            const uint32_t req_vcpus = static_cast<uint32_t>(argument >> SYLE_GUEST_CREATE_VCPU_SHIFT);
            if (req_vcpus > 0u)
                vcpus = req_vcpus;
            profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif
            if (vcpus == 0u || vcpus > detail_rt::kMaxRuntimeVcpus)
                return 1;
            uconf cfg{};
            cfg.vcpus = vcpus;
            cfg.ram_sz = detail_rt::kDefaultGuestRamBytes;
            cfg.nested = (profile == SYLE_GUEST_NESTED_BOOT_PROFILE);
#ifdef SYLE_NESTED_EXTENDED_PROFILE
            cfg.acpi_mode = acpi::full;
#endif
            g_rt.nested_mode = cfg.nested;
            if (!g_umach.bind_bridge(&g_krnl_bridge) || !g_umach.conf(cfg) || !g_umach.setup())
                return 1;
            return g_umach.ready() ? 0 : 1;
#else
            (void)argument;
            return g_umach.ready() ? 0 : 1;
#endif
        }

        int umach_start(void *) {
            if (!g_umach.ready())
                return 1;
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            if (!g_vmm || g_rt.vcpu_count == 0u || g_rt.running)
                return 1;
            /* Strictly restore all previously authorized PCI passthrough grants on START from STOPPED. */
            if (g_rt.pt_revoked_on_stop && !detail_rt::krnl_restore_stopped_pci_devices())
                return 1;
#ifdef SYLE_DOMAIN_PROBE
            if (!probe::begin()) return 1;
#endif
            const uint64_t batch_start_ns = detail_rt::krnl_host_now_ns(nullptr);
            bool has_burst_cpu = false;
            uint32_t burst_cpu = 0u;
            unsigned burst_steps = 0u;
            uint64_t burst_start_ns = batch_start_ns;
            for (unsigned batch_iter = 0u; batch_iter < 256u; ++batch_iter) {
                detail_rt::krnl_pt_deliver_pending_irqs();
                if (g_rt.pc_fw_registered) {
                    if (auto *bsp = g_vmm->cpu(0u); bsp && bsp->apic()) {
                        for (uint32_t e = g_rt.pc_fw.take_eoi_count(); e > 0u; --e)
                            bsp->apic()->eoi();
                    }
                    g_rt.pc_fw.poll_pit0();
                    g_rt.pc_fw.poll_hpet();
                    if (g_rt.uart_registered) {
                        if (g_rt.uart.rc > 0u)
                            (void)linux_uart_tick(&g_rt.uart, 1u);
                        g_rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&g_rt.uart));
                    }
                    if (g_rt.virtio_disk_registered)
                        g_rt.pc_fw.set_irq_level(5u,
                                                 !(g_rt.virtio_disk.command & 0x400u) && g_rt.virtio_disk.isr != 0u);
                    if (g_rt.pc_fw.has_pending_irq() && !g_vmm->irq().has_pending(0u)) {
                        if (auto *bsp = g_vmm->cpu(0u); bsp && bsp->hw()) {
                            hv_gprs bsp_regs{};
                            if (bsp->hw()->get_regs(bsp_regs) == hv_status::ok &&
                                (bsp_regs.rflags & UINT64_C(0x200)) != 0u) {
                                uint8_t pic_vec = 0u;
                                if (g_rt.pc_fw.pop_irq(pic_vec)) {
                                    ++g_rt.perf.irq_pic;
                                    g_rt.perf.irq_last_vec = pic_vec;
                                    g_rt.perf.irq_last_dest = 0u;
                                    if (auto *apic0 = bsp->apic()) {
                                        if (!apic0->inject(pic_vec, vlapic::mode_fixed_edge))
                                            ++g_rt.perf.irq_pic_fail;
                                    } else {
                                        ++g_rt.perf.irq_pic_fail;
                                    }
                                }
                            } else {
                                (void)bsp->hw()->request_irq_window(true);
                            }
                        }
                    }
                }
#ifdef SYLE_HOST_SMP
                {
                    const uint32_t online_par = detail_rt::krnl_pcpu_count(nullptr);
                    if (g_rt.vcpu_count > 1u && g_rt.vcpu_count <= 32u && online_par >= g_rt.vcpu_count &&
                        g_vmm->operational()) {
                        uint32_t all_online_mask = 0u;
                        unsigned runnable_count = 0u;
                        for (uint32_t id = 0u; id < g_rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                            if (!g_vmm->cpu(id))
                                continue;
                            if (id >= 1u) {
                                if (id > g_rt.host_ap_count || (id - 1u) >= HOST_AP_LIMIT)
                                    continue;
                                const auto &slot = g_rt.aps[id - 1u];
                                if (!krnl::cpu::ref().ap_online(slot.handle) ||
                                    __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
                                    continue;
                            }
                            all_online_mask |= (UINT32_C(1) << id);
                            if (g_vmm->guest_vm().cpu_runnable(id))
                                ++runnable_count;
                        }
                        if (runnable_count >= 2u) {
                            const uint32_t run_mask = all_online_mask;
                            has_burst_cpu = false;
                            burst_steps = 0u;
                            hv_exit par_exits[detail_rt::kMaxRuntimeVcpus]{};
                            exit_act par_acts[detail_rt::kMaxRuntimeVcpus]{};
                            bool par_retired[detail_rt::kMaxRuntimeVcpus]{};
                            uint64_t par_dts[detail_rt::kMaxRuntimeVcpus]{};
                            uint32_t launched_mask = 0u;
                            bool any_launch_failed = false;
                            bool unconfirmed = false;
                            const uint64_t round_t0 = detail_rt::krnl_host_now_ns(nullptr);
                            const uint64_t round_deadline = round_t0 + UINT64_C(2000000);
                            if (g_rt.perf.window_start_ns == 0u)
                                g_rt.perf.window_start_ns = round_t0;
                            __atomic_store_n(&g_rt.par_stop, 0u, __ATOMIC_RELEASE);
                            g_rt.par_last_poll_ns = round_t0;
                            g_rt.running = true;
                            {
                                auto *round = g_round.begin(g_vmm->guest_vm(), run_mask);
                                if (!round)
                                    return 1;
                                if (round->status() != hv_status::ok) {
                                    const bool busy = round->status() == hv_status::busy;
                                    g_round.joined();
                                    g_rt.running = false;
                                    return busy ? 0 : 1;
                                }
                                for (uint32_t id = 1u; id < g_rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                    if ((run_mask & (UINT32_C(1) << id)) == 0u)
                                        continue;
                                    if (detail_rt::krnl_launch_ap_round_step(id, id, round, round_deadline)) {
                                        launched_mask |= (UINT32_C(1) << id);
                                    } else {
                                        any_launch_failed = true;
                                        __atomic_store_n(&g_rt.par_stop, 1u, __ATOMIC_RELEASE);
                                        break;
                                    }
                                }
                                if (!any_launch_failed && (run_mask & 1u) != 0u) {
                                    par_acts[0] =
                                        detail_rt::krnl_step_cpu_in_round(*round, 0u, 0u, round_deadline, par_exits[0]);
                                    par_retired[0] = true;
                                }
                                for (uint32_t id = 1u; id < g_rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                    if ((launched_mask & (UINT32_C(1) << id)) == 0u)
                                        continue;
                                    const auto st = detail_rt::krnl_join_ap_round_step(id, par_exits[id], par_acts[id],
                                                                                       par_dts[id]);
                                    if (st == smp_call_status::ok) {
                                        par_retired[id] = true;
                                    } else {
                                        unconfirmed = true;
                                        __atomic_store_n(&g_rt.par_stop, 1u, __ATOMIC_RELEASE);
                                    }
                                }
                                // Retain all gates and running until STOP/REAP proves every AP idle.
                                if (unconfirmed)
                                    return 1;
                                g_round.joined();
                            }
                            g_rt.running = false;
                            const uint64_t round_t1 = detail_rt::krnl_host_now_ns(nullptr);
                            detail_rt::krnl_pt_deliver_pending_irqs();
                            if (any_launch_failed)
                                return 1;
                            auto log_dec_par = [](uint64_t v) noexcept {
                                char buf[24];
                                unsigned pos = 23u;
                                buf[pos] = '\0';
                                if (v == 0u) {
                                    buf[--pos] = '0';
                                } else {
                                    while (v > 0u && pos > 0u) {
                                        buf[--pos] = static_cast<char>('0' + (v % 10u));
                                        v /= 10u;
                                    }
                                }
                                log_text(buf + pos);
                            };
                            bool any_power_off = false;
                            for (uint32_t id = 0u; id < g_rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                if ((run_mask & (UINT32_C(1) << id)) == 0u)
                                    continue;
                                if (!par_retired[id])
                                    return 1;
                                const auto comp = detail_rt::classify_step_completion(par_retired[id], par_acts[id]);
                                if (comp == detail_rt::step_completion::power_off ||
                                    (comp == detail_rt::step_completion::publish && g_rt.pc_fw.poweroff_requested())) {
                                    any_power_off = true;
                                } else if (comp != detail_rt::step_completion::publish &&
                                           comp != detail_rt::step_completion::retry_no_commit) {
                                    log_text("FAIL vcpu=");
                                    log_dec_par(id);
                                    log_text(" raw=");
                                    log_dec_par(par_exits[id].raw_reason);
                                    log_text(" act=");
                                    log_dec_par(static_cast<uint64_t>(par_acts[id]));
                                    log_text(" qual=");
                                    log_hex(par_exits[id].qual);
                                    log_text(" gpa=");
                                    log_hex(par_exits[id].guest_phys);
                                    log_text("\n");
                                    return 1;
                                }
                            }
                            if (any_power_off) {
                                if (!g_umach.quiesce() || !g_umach.flush())
                                    return 1;
                                return SYLE_GUEST_POWERED_OFF;
                            }
                            if (round_t1 >= g_rt.perf.window_start_ns + UINT64_C(5000000000)) {
                                auto &pf = g_rt.perf;
                                const uint64_t win_ms = (round_t1 - pf.window_start_ns) / UINT64_C(1000000);
                                log_text("PERF(PAR) ms=");
                                log_dec_par(win_ms);
                                log_text(" steps=");
                                log_dec_par(pf.steps);
                                log_text(" bsp_ms=");
                                log_dec_par(pf.step_ns / UINT64_C(1000000));
                                log_text("(pre=");
                                log_dec_par(pf.pre_ns / UINT64_C(1000000));
                                log_text(",mm=");
                                log_dec_par(pf.mmio_ns / UINT64_C(1000000));
                                log_text(",io=");
                                log_dec_par(pf.io_ns / UINT64_C(1000000));
                                log_text(") mmio=");
                                log_dec_par(pf.exit_mmio);
                                log_text("(ap=");
                                log_dec_par(pf.mmio_lapic);
                                log_text(",ioa=");
                                log_dec_par(pf.mmio_ioapic);
                                log_text(",hp=");
                                log_dec_par(pf.mmio_hpet);
                                log_text(") io=");
                                log_dec_par(pf.exit_io);
                                log_text(" msr=");
                                log_dec_par(pf.exit_msr);
                                log_text(" pre=");
                                log_dec_par(pf.exit_preempt);
                                log_text(" hlt=");
                                log_dec_par(pf.exit_hlt);
                                log_text(" vio=");
                                log_dec_par(pf.virtio_notifies);
                                log_text("(");
                                log_dec_par(pf.virtio_ns / UINT64_C(1000000));
                                log_text("ms)");
                                if (g_rt.virtio_disk_registered) {
                                    const auto &disk = g_rt.virtio_disk;
                                    log_text(" blk[cmd/status/q/used/isr]=");
                                    log_dec_par(disk.command);
                                    log_text("/");
                                    log_dec_par(disk.status);
                                    log_text("/");
                                    log_dec_par(disk.pfn != 0);
                                    log_text("/");
                                    log_dec_par(disk.backend.index);
                                    log_text("/");
                                    log_dec_par(disk.isr);
                                    log_text(" irq5[try/miss/ack]=");
                                    log_dec_par(pf.disk_irq_attempts);
                                    log_text("/");
                                    log_dec_par(pf.disk_irq_missed);
                                    log_text("/");
                                    log_dec_par(pf.disk_isr_acks);
                                }
                                log_text(" c0=");
                                log_dec_par(pf.vcpu_steps[0]);
                                log_text(" c1=");
                                log_dec_par(pf.vcpu_steps[1]);
                                if (g_rt.vcpu_count > 2u) {
                                    log_text(" c2=");
                                    log_dec_par(pf.vcpu_steps[2]);
                                }
                                if (g_rt.vcpu_count > 3u) {
                                    log_text(" c3=");
                                    log_dec_par(pf.vcpu_steps[3]);
                                }
                                log_text("\n");
                                pf = {};
                                pf.window_start_ns = round_t1;
                            }
                            if (g_rt.ramfb_active && g_rt.display_bound) {
                                if (g_rt.last_ramfb_present_ns == 0u || round_t1 < g_rt.last_ramfb_present_ns ||
                                    (round_t1 - g_rt.last_ramfb_present_ns) >= UINT64_C(100000000)) {
                                    detail_rt::krnl_display_present_ramfb();
                                    g_rt.last_ramfb_present_ns = round_t1;
                                }
                            }
                            if ((g_rt.uart_registered && g_rt.uart.tc > 0u) ||
                                round_t1 >= batch_start_ns + UINT64_C(4000000))
                                return 0;
                            if ((batch_iter & 63u) == 63u) {
                                uint8_t com1_lsr = 0u;
                                __asm__ volatile("inb %1, %0" : "=a"(com1_lsr) : "Nd"(static_cast<uint16_t>(0x3fdu)));
                                if ((com1_lsr & 1u) != 0u)
                                    return 0;
                            }
                            continue;
                        }
                    }
                }
#endif
                uint32_t chosen = 0u;
                if (has_burst_cpu && burst_cpu < g_rt.vcpu_count) {
                    auto *bvc = g_vmm->cpu(burst_cpu);
                    if (bvc && (!bvc->halted() || (!bvc->waiting_sipi() && g_vmm->irq().has_pending(burst_cpu)))) {
                        chosen = burst_cpu;
                    } else {
                        has_burst_cpu = false;
                        burst_steps = 0u;
                    }
                }
                if (!has_burst_cpu) {
                    const auto selected = g_vmm->next_run_cpu();
                    if (selected.status == hv_status::busy)
                        return 0;  // Boundedly return to the management loop; no CPU dispatched.
                    if (selected.status != hv_status::ok || selected.cpu >= g_rt.vcpu_count)
                        return 1;
                    chosen = selected.cpu;
                    burst_cpu = chosen;
                    burst_steps = 0u;
                    burst_start_ns = detail_rt::krnl_host_now_ns(nullptr);
                }
                const uint32_t self_pcpu = detail_rt::krnl_current_pcpu(nullptr);
                g_rt.pending_pio[chosen] = {};
                g_rt.current_step_vcpu = chosen;
                g_rt.running = true;
                hv_exit exit{};
                exit_act act = exit_act::fault;
                bool step_retired = false;
                auto log_dec = [](uint64_t v) noexcept {
                    char buf[24];
                    unsigned pos = 23u;
                    buf[pos] = '\0';
                    if (v == 0u) {
                        buf[--pos] = '0';
                    } else {
                        while (v > 0u && pos > 0u) {
                            buf[--pos] = static_cast<char>('0' + (v % 10u));
                            v /= 10u;
                        }
                    }
                    log_text(buf + pos);
                };
                const uint64_t step_t0 = detail_rt::krnl_host_now_ns(nullptr);
                if (g_rt.perf.window_start_ns == 0u)
                    g_rt.perf.window_start_ns = step_t0;
#ifdef SYLE_HOST_SMP
                const uint32_t online = detail_rt::krnl_pcpu_count(nullptr);
                const uint32_t target_pcpu = (online > 1u) ? (chosen % online) : self_pcpu;
                if (target_pcpu != self_pcpu) {
                    if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT) {
                        act = exit_act::fault;
                    } else {
                        auto &slot = g_rt.aps[target_pcpu - 1u];
                        if (!krnl::cpu::ref().ap_online(slot.handle) ||
                            __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u) {
                            act = exit_act::fault;
                        } else {
                            const auto st = detail_rt::krnl_call_ap_step(target_pcpu, chosen, exit, act);
                            if (st == smp_call_status::ok) {
                                step_retired = true;
                            } else if (st == smp_call_status::timed_out_unconfirmed) {
                                return 1;  // Drain before touching device or performance state again.
                            } else {
                                act = exit_act::fault;
                            }
                        }
                    }
                } else {
                    act = detail_rt::krnl_step_cpu_local(chosen, self_pcpu, exit);
                    step_retired = true;
                }
#else
                act = detail_rt::krnl_step_cpu_local(chosen, self_pcpu, exit);
                step_retired = true;
#endif
                g_rt.running = false;
#ifdef SYLE_DOMAIN_PROBE
                if (step_retired && !probe::interleave()) return 1;
#endif
                const uint64_t step_t1 = detail_rt::krnl_host_now_ns(nullptr);
                if (step_retired) {
                    auto &pf = g_rt.perf;
                    ++pf.steps;
                    if (chosen < detail_rt::kMaxRuntimeVcpus)
                        ++pf.vcpu_steps[chosen];
                    const uint64_t step_dt = (step_t1 >= step_t0) ? (step_t1 - step_t0) : 0u;
                    pf.step_ns += step_dt;
                    switch (exit.reason) {
                        case exit_reason::io:
                            ++pf.exit_io;
                            pf.io_ns += step_dt;
                            pf.last_io_port = static_cast<uint16_t>(exit.qual >> 16);
                            break;
                        case exit_reason::mmio:
                        case exit_reason::ept_npt_violation: {
                            ++pf.exit_mmio;
                            pf.mmio_ns += step_dt;
                            const uint64_t pg = exit.guest_phys & ~UINT64_C(4095);
                            if (pg == UINT64_C(0xfee00000))
                                ++pf.mmio_lapic;
                            else if (pg == UINT64_C(0xfec00000))
                                ++pf.mmio_ioapic;
                            else if (pg == UINT64_C(0xfed00000))
                                ++pf.mmio_hpet;
                            else
                                ++pf.mmio_other;
                            break;
                        }
                        case exit_reason::cr_access:
                            ++pf.exit_cr8;
                            break;
                        case exit_reason::cpuid:
                            ++pf.exit_cpuid;
                            break;
                        case exit_reason::msr_read:
                        case exit_reason::msr_write:
                            ++pf.exit_msr;
                            break;
                        case exit_reason::hlt:
                            ++pf.exit_hlt;
                            break;
                        case exit_reason::ext_irq:
                        case exit_reason::preemption_timer:
                        case exit_reason::pause:
                            ++pf.exit_preempt;
                            pf.pre_ns += step_dt;
                            break;
                        case exit_reason::irq_window:
                        case exit_reason::tpr_below_threshold:
                            ++pf.exit_irq_win;
                            break;
                        default:
                            ++pf.exit_other;
                            break;
                    }
                    if (step_t1 >= pf.window_start_ns + UINT64_C(5000000000)) {
                        const uint64_t win_ms = (step_t1 - pf.window_start_ns) / UINT64_C(1000000);
                        log_text("PERF ms=");
                        log_dec(win_ms);
                        log_text(" steps=");
                        log_dec(pf.steps);
                        log_text(" step_ms=");
                        log_dec(pf.step_ns / UINT64_C(1000000));
                        log_text("(pre=");
                        log_dec(pf.pre_ns / UINT64_C(1000000));
                        log_text(",mm=");
                        log_dec(pf.mmio_ns / UINT64_C(1000000));
                        log_text(",io=");
                        log_dec(pf.io_ns / UINT64_C(1000000));
                        log_text(") cr8=");
                        log_dec(pf.exit_cr8);
                        log_text(" mmio=");
                        log_dec(pf.exit_mmio);
                        log_text("(ap=");
                        log_dec(pf.mmio_lapic);
                        log_text(",ioa=");
                        log_dec(pf.mmio_ioapic);
                        log_text(",hp=");
                        log_dec(pf.mmio_hpet);
                        log_text(",o=");
                        log_dec(pf.mmio_other);
                        log_text(") io=");
                        log_dec(pf.exit_io);
                        log_text(" msr=");
                        log_dec(pf.exit_msr);
                        log_text(" cpu=");
                        log_dec(pf.exit_cpuid);
                        log_text(" pre=");
                        log_dec(pf.exit_preempt);
                        log_text(" hlt=");
                        log_dec(pf.exit_hlt);
                        log_text(" irqw=");
                        log_dec(pf.exit_irq_win);
                        log_text(" vio=");
                        log_dec(pf.virtio_notifies);
                        log_text("(");
                        log_dec(pf.virtio_ns / UINT64_C(1000000));
                        log_text("ms)");
                        log_text(" irq(ioa=");
                        log_dec(pf.irq_ioapic);
                        log_text(",ioaf=");
                        log_dec(pf.irq_ioapic_fail);
                        log_text(",pic=");
                        log_dec(pf.irq_pic);
                        log_text(",picf=");
                        log_dec(pf.irq_pic_fail);
                        log_text(",pin=");
                        log_dec(pf.irq_last_pin);
                        log_text(",vec=");
                        log_dec(pf.irq_last_vec);
                        log_text(",dst=");
                        log_dec(pf.irq_last_dest);
                        log_text(",low=");
                        log_hex(pf.irq_last_low);
                        log_text(",high=");
                        log_hex(pf.irq_last_high);
                        log_text(")");
                        log_text(" hpet(exp=");
                        log_dec(g_rt.pc_fw.hpet_expirations());
                        log_text(",ack=");
                        log_dec(g_rt.pc_fw.hpet_status_clears());
                        log_text(",rd=");
                        log_dec(g_rt.pc_fw.hpet_status_reads());
                        log_text(",wr=");
                        log_dec(g_rt.pc_fw.hpet_status_writes());
                        log_text(",last=");
                        log_dec(g_rt.pc_fw.hpet_last_status_write());
                        log_text(")");
                        log_text(" vcfg=");
                        log_dec(pf.vrt_cfg);
                        log_text(" lio=");
                        log_dec(pf.last_io_port);
                        log_text(" c0=");
                        log_dec(pf.vcpu_steps[0]);
                        if (g_rt.vcpu_count > 1u) {
                            log_text(" c1=");
                            log_dec(pf.vcpu_steps[1]);
                        }
                        if (auto *vc0 = g_vmm->cpu(0u); vc0) {
                            log_text(" lapic0(timer=");
                            log_dec(vc0->timer_injections());
                            log_text(",timerf=");
                            log_dec(vc0->timer_injection_failures());
                            log_text(",ipi=");
                            log_dec(vc0->ipi_injections());
                            log_text(",ipif=");
                            log_dec(vc0->ipi_injection_failures());
                            log_text(")");
                        }
                        if (g_rt.vcpu_count > 1u) {
                            if (auto *vc1 = g_vmm->cpu(1u); vc1) {
                                log_text(" lapic1(timer=");
                                log_dec(vc1->timer_injections());
                                log_text(",timerf=");
                                log_dec(vc1->timer_injection_failures());
                                log_text(",ipi=");
                                log_dec(vc1->ipi_injections());
                                log_text(",ipif=");
                                log_dec(vc1->ipi_injection_failures());
                                log_text(")");
                            }
                        }
                        auto log_hex_inline = [](uint64_t v) noexcept {
                            static constexpr char kHex[] = "0123456789abcdef";
                            char buf[19];
                            buf[0] = '0';
                            buf[1] = 'x';
                            for (unsigned i = 0u; i < 16u; ++i)
                                buf[2u + i] = kHex[(v >> ((15u - i) * 4u)) & 0xfu];
                            buf[18] = '\0';
                            log_text(buf);
                        };
                        if (auto *vc0 = g_vmm->cpu(0u); vc0 && vc0->hw()) {
                            hv_gprs g0{};
                            if (vc0->hw()->get_regs(g0) == hv_status::ok) {
                                log_text(" r0=");
                                log_hex_inline(g0.rip);
                            }
                        }
                        if (g_rt.vcpu_count > 1u) {
                            if (auto *vc1 = g_vmm->cpu(1u); vc1 && vc1->hw() && pf.vcpu_steps[1] > 0u) {
                                hv_gprs g1{};
                                if (vc1->hw()->get_regs(g1) == hv_status::ok) {
                                    log_text(" r1=");
                                    log_hex_inline(g1.rip);
                                }
                            }
                        }
                        log_text("\n");
                        pf = {};
                        pf.window_start_ns = step_t1;
                    }
                }
                detail_rt::krnl_pt_deliver_pending_irqs();
                auto &pio_done = g_rt.pending_pio[chosen];
                const auto completion = detail_rt::classify_step_completion(step_retired, act);
                if (completion == detail_rt::step_completion::retry_no_commit) {
                    pio_done = {};
                    return 0;  // Unentered turn; never publish staged firmware I/O.
                }
                if (completion == detail_rt::step_completion::power_off ||
                    (completion == detail_rt::step_completion::publish && g_rt.pc_fw.poweroff_requested())) {
                    pio_done = {};
                    /* SYLE_GUEST_POWERED_OFF may only be published once guest, L2, PCI DMA, and storage are quiescent.
                     */
                    if (!g_umach.quiesce()) {
                        log_text("M2.POWEROFF_QUIESCE_FAILED running=");
                        log_hex(g_rt.running);
                        log_text(" vcpus=");
                        log_hex(g_rt.vcpu_count);
                        log_text(" pt_grants=");
                        log_hex(g_rt.pt_grant_count);
                        log_text(" pt_stopped=");
                        log_hex(g_rt.pt_stopped_count);
                        log_text(" dma=");
                        log_hex(host_dma_active());
                        log_text("\n");
                        return 1;
                    }
                    if (!g_umach.flush()) {
                        log_text("M2.POWEROFF_FLUSH_FAILED running=");
                        log_hex(g_rt.running);
                        log_text(" virtio_failed=");
                        log_hex(g_rt.virtio_disk.failed);
                        log_text(" disk_pending=");
                        log_hex(g_rt.boot_store.pending);
                        log_text(" disk_servicing=");
                        log_hex(g_rt.boot_store.servicing);
                        log_text("\n");
                        return 1;
                    }
                    return SYLE_GUEST_POWERED_OFF;
                }
                if (completion == detail_rt::step_completion::publish) {
                    if (pio_done.has_fwcfg_sel)
                        g_rt.fw_cfg_selector = pio_done.fwcfg_sel;
                    if (pio_done.has_fwcfg_cursor)
                        g_rt.fw_cfg_cursor = pio_done.fwcfg_cursor;
                    if (pio_done.has_fwcfg_dma_hi)
                        g_rt.fw_cfg_dma_hi = pio_done.fwcfg_dma_hi;
                    if (pio_done.has_ramfb) {
                        g_rt.ramfb_addr = pio_done.ramfb_addr;
                        g_rt.ramfb_width = pio_done.ramfb_width;
                        g_rt.ramfb_height = pio_done.ramfb_height;
                        g_rt.ramfb_stride = pio_done.ramfb_stride;
                        g_rt.ramfb_active = true;
                    }
                    pio_done = {};
                    if (g_rt.ramfb_active && g_rt.display_bound) {
                        const uint64_t present_now = detail_rt::krnl_host_now_ns(nullptr);
                        if (g_rt.last_ramfb_present_ns == 0u || present_now < g_rt.last_ramfb_present_ns ||
                            (present_now - g_rt.last_ramfb_present_ns) >= UINT64_C(100000000)) {
                            detail_rt::krnl_display_present_ramfb();
                            g_rt.last_ramfb_present_ns = present_now;
                        }
                    }
                    const bool fast_exit =
                        (exit.reason == exit_reason::mmio || exit.reason == exit_reason::ept_npt_violation ||
                         exit.reason == exit_reason::io || exit.reason == exit_reason::msr_read ||
                         exit.reason == exit_reason::msr_write || exit.reason == exit_reason::cpuid ||
                         exit.reason == exit_reason::cr_access || exit.reason == exit_reason::irq_window);
                    if (fast_exit && act == exit_act::cont && ++burst_steps < 16u &&
                        step_t1 < burst_start_ns + UINT64_C(500000)) {
                        has_burst_cpu = true;
                        burst_cpu = chosen;
                    } else {
                        has_burst_cpu = false;
                        burst_steps = 0u;
                    }
                    if ((g_rt.uart_registered && g_rt.uart.tc > 0u) || act == exit_act::halt ||
                        step_t1 >= batch_start_ns + UINT64_C(4000000))
                        return 0;
                    if ((batch_iter & 63u) == 63u) {
                        uint8_t com1_lsr = 0u;
                        __asm__ volatile("inb %1, %0" : "=a"(com1_lsr) : "Nd"(static_cast<uint16_t>(0x3fdu)));
                        if ((com1_lsr & 1u) != 0u)
                            return 0;
                    }
                    continue;
                }
                pio_done = {};
                log_text("FAIL vcpu=");
                log_dec(chosen);
                log_text(" raw=");
                log_dec(exit.raw_reason);
                log_text(" act=");
                log_dec(static_cast<uint64_t>(act));
                log_text(" qual=");
                log_hex(exit.qual);
                log_text(" gpa=");
                log_hex(exit.guest_phys);
                log_text("\n");
                return 1;
            }
            return 0;
#else
            return 0;
#endif
        }

        int umach_stop(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            if (g_umach.faulted())
                return (krnl_bridge_quiesce(nullptr) && krnl_bridge_flush(nullptr)) ? 0 : 1;
            return (g_umach.quiesce() && g_umach.flush()) ? 0 : 1;
#else
            if (g_umach.faulted())
                return 0;
            return (g_umach.quiesce() && g_umach.flush()) ? 0 : 1;
#endif
        }

        int umach_release(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
#endif
            g_console.reset();
            return g_umach.reap() ? 0 : 1;
        }

#ifdef SYLE_KERNEL
        struct session_ops {
            bool online(unsigned id) const noexcept {
#ifdef SYLE_HOST_SMP
                if (id) {
                    const auto &slot = g_rt.aps[id - 1u];
                    return krnl::cpu::ref().ap_online(slot.handle);
                }
#endif
                return id == 0u;
            }

            bool active(unsigned id) const noexcept {
#ifdef SYLE_HOST_SMP
                if (id)
                    return __atomic_load_n(&g_rt.aps[id - 1u].vmx_ready, __ATOMIC_ACQUIRE) != 0u;
#endif
                return detail_rt::krnl_hv_pcpu_active(id);
            }

            bool open(unsigned id) const noexcept {
#ifdef SYLE_HOST_SMP
                if (id)
                    return detail_rt::krnl_call_ap_open(id) == smp_call_status::ok;
#endif
                return detail_rt::krnl_hv_pcpu_open(id);
            }

            bool close(unsigned id) const noexcept {
#ifdef SYLE_HOST_SMP
                if (id)
                    return detail_rt::krnl_call_ap_close(id) == smp_call_status::ok;
#endif
                return detail_rt::krnl_hv_pcpu_close(id);
            }

            bool drain() const noexcept {
#ifdef SYLE_HOST_SMP
                return drain_steps();
#else
                return true;
#endif
            }
        };
#ifdef SYLE_HOST_SMP
        constinit detail_rt::session_ownership<HOST_AP_LIMIT + 1u> g_sessions{};
#else
        constinit detail_rt::session_ownership<1u> g_sessions{};
#endif
#endif

        int umach_acquire(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            session_ops ops;
            unsigned count = 1u;
#ifdef SYLE_HOST_SMP
            count += g_rt.host_ap_count;
#endif
            if (!g_sessions.acquire(count, ops)) {
                if (!g_sessions.release(ops))
                    log_text("M1.SESSION_ROLLBACK_PENDING\n");
                return 1;
            }
#endif
            return 0;
        }

        int umach_release_res(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            session_ops ops;
            return g_sessions.release(ops) ? 0 : 1;
#else
            return 0;
#endif
        }

        int umach_console_send(void *, uint8_t byte) {
            if (!g_umach.ready())
                return -SYLE_GUEST_EBUSY;
#ifdef SYLE_KERNEL
            if (g_rt.uart_registered) {
                bool accepted = false;
                if (!linux_uart_receive(&g_rt.uart, byte, &accepted) || !accepted)
                    return -SYLE_GUEST_EBUSY;
                return 0;
            }
#endif
            if (g_console.rx_count >= console_queue::kRxCap)
                return -SYLE_GUEST_EBUSY;
            const size_t tail = (g_console.rx_head + g_console.rx_count) % console_queue::kRxCap;
            g_console.rx[tail] = byte;
            ++g_console.rx_count;
            return 0;
        }

        int umach_console_recv(void *) {
#ifdef SYLE_KERNEL
            if (g_rt.uart_registered && g_rt.uart.tc > 0u) {
                uint8_t byte = 0;
                if (linux_uart_drain(&g_rt.uart, &byte))
                    return static_cast<int>(byte);
            }
#endif
            if (g_console.tx_count == 0u)
                return -SYLE_GUEST_EBUSY;
            const uint8_t byte = g_console.tx[g_console.tx_head];
            g_console.tx_head = (g_console.tx_head + 1u) % console_queue::kTxCap;
            --g_console.tx_count;
            return static_cast<int>(byte);
        }

        int umach_console_space(void *) {
#ifdef SYLE_KERNEL
            if (g_rt.uart_registered) {
                const size_t cap = (g_rt.uart.fcr & 1u) ? LUART_CAPACITY : 1u;
                return g_rt.uart.rc < cap ? static_cast<int>(cap - g_rt.uart.rc) : 0;
            }
#endif
            return static_cast<int>(console_queue::kRxCap - g_console.rx_count);
        }
    }  // namespace

    bool install() noexcept {
        if (g_installed)
            return false;
        g_console.reset();
        constexpr guest_backend backend{
            umach_prepare,      umach_start,        umach_stop,          umach_release,
            umach_console_send, umach_console_recv, umach_console_space,
        };
        constexpr hv_instance_resources resources{
            umach_acquire,
            umach_release_res,
        };
        vmm *root = syle::register_machine(backend, &g_umach, resources, &g_umach);
        if (!root)
            return false;
        g_vmm = root;
        g_installed = true;
        return true;
    }

#if defined(SYLE_KERNEL) && defined(SYLE_HOST_SMP)
    bool start_host_smp(const struct syle_boot_info *boot, const krnl::cpu::topology &topo,
                        const char *&err_out) noexcept {
        uint32_t n = topo.enabled_count ? topo.enabled_count : 1u;
        if (n > detail_rt::kMaxRuntimeVcpus)
            n = detail_rt::kMaxRuntimeVcpus;
        g_rt.host_discovered_pcpus = n;
        __atomic_store_n(&g_rt.host_online_pcpus, 1u, __ATOMIC_RELEASE);
        g_rt.host_x2apic = topo.x2apic;
        g_rt.host_apic_ids[0] = topo.bsp_id;
        for (uint32_t i = 1u; i < n && (i - 1u) < HOST_AP_LIMIT; ++i)
            g_rt.host_apic_ids[i] = topo.ap_ids[i - 1u];
        g_rt.host_topology_ready = true;

        if (n <= 1u)
            return true;

        uint32_t ap_count = n - 1u;
        if (ap_count > HOST_AP_LIMIT)
            ap_count = HOST_AP_LIMIT;
        krnl::cpu::ap_ref handles[HOST_AP_LIMIT]{};
        if (!krnl::cpu::ref().prepare_workers(*boot, topo, krnl::cpu::wake_mode::poll, ap_count, handles,
                                              detail_rt::krnl_bsp_invept)) {
            err_out = "HOST PARALLEL AP PREPARE FAILED";
            return false;
        }
        g_rt.host_bsp_apic = krnl::cpu::ref().bind_apic(topo.lapic_base, topo.x2apic);
        if (!krnl::cpu::ref().apic_init_local(g_rt.host_bsp_apic)) {
            err_out = "HOST PARALLEL BSP APIC INIT FAILED";
            return false;
        }
        g_rt.host_ap_count = ap_count;
        for (uint32_t i = 0; i < ap_count; ++i) {
            g_rt.aps[i].handle = handles[i];
            if (krnl::cpu::ref().start_ap(handles[i], g_rt.host_bsp_apic) !=
                krnl::cpu::ap_start_result::started) {
                err_out = "HOST PARALLEL AP START FAILED";
                return false;
            }
            __atomic_store_n(&g_rt.host_online_pcpus, i + 2u, __ATOMIC_RELEASE);
        }
        return true;
    }
#endif

#ifdef SYLE_KERNEL
    void set_boot_acpi_rsdp(uint64_t rsdp) noexcept {
        g_rt.acpi_rsdp = rsdp;
    }

    bool bind_firmware_disk(const void *p, size_t n) noexcept {
        if (g_rt.disk_bound || !p || n != 64u * 1024u * 1024u)
            return false;
        g_rt.disk_bytes = static_cast<const uint8_t *>(p);
        g_rt.disk_size = n;
        g_rt.disk_bound = true;
        return true;
    }

    bool bind_firmware_display(const struct syle_framebuffer *f) noexcept {
        if (g_rt.display_bound || !f || f->valid != 1u || f->format > 1u || !f->base || (f->base & 3u) || !f->width ||
            !f->height || f->width > 8192u || f->height > 8192u || f->stride < f->width || f->stride > 8192u ||
            static_cast<uint64_t>(f->stride) * f->height * 4u > f->size || f->base > UINT64_MAX - f->size)
            return false;
        g_rt.framebuffer = *f;
        g_rt.display_bound = true;
        return true;
    }

    void probe_early_storage() noexcept {
        if (g_rt.early_storage_probed)
            return;
        g_rt.early_storage_probed = true;
        log_text("EARLY.PAGING_READY storage_probe_begin\n");
        if (!host_block_bind(&g_rt.boot_store))
            log_text("EARLY.STORAGE_PROBE_FAILED\n");
    }
#endif

}  // namespace syle::mach

#ifdef SYLE_KERNEL
struct syle_boot_info;

namespace {
    const char *g_firmware_host_start_err = "HOST PARALLEL START FAILED";
}  // namespace

extern "C" bool firmware_managed_host_start(const struct syle_boot_info *boot) {
    if (!boot || boot->memory_map_bytes == 0u) {
        g_firmware_host_start_err = "HOST PARALLEL BOOT INFO INVALID";
        return false;
    }
    syle::mach::set_boot_acpi_rsdp(boot->acpi_rsdp);
#ifdef SYLE_HOST_SMP
    if (boot->acpi_rsdp == 0u) {
        g_firmware_host_start_err = "HOST PARALLEL ACPI RSDP MISSING";
        return false;
    }
    krnl::cpu::topology topo{};
    if (krnl::cpu::ref().discover_topology(*boot, topo) != krnl::cpu::topology_result::ok || topo.enabled_count == 0u) {
        g_firmware_host_start_err = "HOST PARALLEL ACPI TOPOLOGY INVALID";
        return false;
    }
    if (!syle::mach::start_host_smp(boot, topo, g_firmware_host_start_err))
        return false;
#endif
    return true;
}

extern "C" const char *firmware_managed_host_error(void) {
    return g_firmware_host_start_err;
}

extern "C" bool firmware_disk_bind(const void *p, size_t n) {
    return syle::mach::bind_firmware_disk(p, n);
}

extern "C" bool firmware_display_bind(const struct syle_framebuffer *f) {
    return syle::mach::bind_firmware_display(f);
}

extern "C" void firmware_early_storage(void) {
    syle::mach::probe_early_storage();
}

extern "C" int firmware_power_menu_key(void) {
    const uint8_t st = host_i8042_status();
    if ((st & 0x01u) == 0u || (st & 0x20u) != 0u)
        return SYLE_HOST_CONSOLE_EMPTY;
    const uint8_t sc = host_i8042_read_data();
    if (sc == 0x02u)
        return '1';
    if (sc == 0x03u)
        return '2';
    if (sc == 0x04u)
        return '3';
    if (sc == 0x1cu)
        return '\r';
    if (sc == 0x01u)
        return 27;
    return SYLE_HOST_CONSOLE_EMPTY;
}
#endif

#endif /* SYLE_KERNEL */
