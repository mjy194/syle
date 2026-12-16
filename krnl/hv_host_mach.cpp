#include "hv_host_runtime.hpp"

#ifdef SYLE_KERNEL
#include "../hvpp/hv/vmx/vmx_backend.hpp"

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
        alignas(hvmem) constinit std::byte g_hvmem_storage[sizeof(hvmem)]{};
        constinit hvmem *g_hvmem{};
        alignas(hvcpu_slot) constinit std::byte g_hwcpu_storage[kMaxRuntimeVcpus][sizeof(hvcpu_slot)]{};
        constinit hvcpu_slot *g_hwcpus[kMaxRuntimeVcpus]{};

        namespace {
            uint64_t krnl_sg_alloc_page(void *) {
                const uint64_t pa = pmm_alloc_page();
                if (!pa)
                    return 0;
                void *va = paging_phys_to_virt(pa);
                if (!va) {
                    (void)pmm_free_page(pa);
                    return 0;
                }
                zero_page(va);
                return pa;
            }
            bool krnl_sg_free_page(void *, uint64_t pa) { return !pa || pmm_free_page(pa) != 0; }
            void *krnl_sg_phys_to_virt(void *, uint64_t pa) { return paging_phys_to_virt(pa); }
            bool krnl_sg_page_rw_wb(void *, uint64_t pa) { return paging_page_rw_wb(pa) != 0; }

            constexpr syle::vmx::backend::native_mem_ops kKernelSgMemOps{
                nullptr, krnl_sg_alloc_page, krnl_sg_free_page, krnl_sg_phys_to_virt, krnl_sg_page_rw_wb,
            };
        }  // namespace

        bool krnl_hv_pcpu_active(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::native_pcpu_active(pcpu_id);
        }
        bool krnl_hv_pcpu_open(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::open_native_pcpu(pcpu_id, kKernelSgMemOps) == hv_status::ok;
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
        using detail_rt::g_hvmem;
        using detail_rt::g_hvmem_storage;
        using detail_rt::g_hwcpu_storage;
        using detail_rt::g_hwcpus;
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
                hops.smp = {nullptr, detail_rt::krnl_current_pcpu, detail_rt::krnl_pcpu_count,
                            detail_rt::krnl_broadcast_invept, detail_rt::krnl_kick_pcpu,
                            detail_rt::krnl_call_on_pcpu, detail_rt::krnl_is_call_retired};
                hops.iommu = detail_rt::krnl_host_iommu_ops();
                hops.pci_cfg = detail_rt::krnl_host_pci_cfg_ops();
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
                if (!g_hvmem || !g_rt.hvmem_held)
                    return true;
                g_hvmem->revoke_mmu();
                if (g_hvmem->close_managed() != hv_status::ok)
                    return false;
                if (g_hvmem->release_managed(g_vmm->arch()) != hv_status::ok)
                    return false;
                g_rt.hvmem_held = false;
                g_rt.hvmem_ready = false;
                return true;
            };

            if (g_rt.hvmem_held && !release_held_stage2())
                return false;
            if (!g_hvmem)
                g_hvmem = ::new (g_hvmem_storage) hvmem();
            if (g_hvmem->acquire_managed(g_vmm->arch()) != hv_status::ok)
                return false;
            g_rt.hvmem_held = true;
            uint64_t root_token = 0;
            const unsigned phys_bits = detail_rt::detect_phys_addr_bits();
            if (g_hvmem->init_managed(phys_bits, detail_rt::krnl_stage2_table_ops(),
                                      detail_rt::krnl_stage2_control_ops(), root_token) != hv_status::ok) {
                (void)release_held_stage2();
                return false;
            }
            hv::mmu mmu{};
            if (g_hvmem->borrow_mmu(mmu) != hv_status::ok) {
                (void)release_held_stage2();
                return false;
            }
            memory_binding_hooks hooks{};
            hooks.tag = &g_umach;
            hooks.context = &g_rt;
            hooks.on_unbind = detail_rt::krnl_mem_on_unbind;
            hooks.on_destroy = detail_rt::krnl_mem_on_destroy;
            hooks.stage2 = g_hvmem;
            if (!g_vmm->attach_memory(mmu, &g_umach, &detail_rt::krnl_mem_service(), hooks, &g_rt.mem_provider)) {
                (void)release_held_stage2();
                return false;
            }
            g_rt.hvmem_ready = true;
            return true;
        }

        bool init_vcpu_reset_state(uint32_t vcpu_id, hvcpu &hw, bool nested_mode) noexcept {
            if (vcpu_id >= detail_rt::kMaxRuntimeVcpus)
                return false;
            syle::vmx::backend::bind_native_entry_area(hw, g_rt.entry_ctxs[vcpu_id], sizeof(g_rt.entry_ctxs[vcpu_id]));

            hv_cpu_controls ctrl{};
            ctrl.intercept_io = true;
            ctrl.intercept_hlt = true;
            ctrl.intercept_cpuid = true;
            ctrl.intercept_msr = true;
            ctrl.enable_nested = nested_mode;
            if (hw.set_controls(ctrl) != hv_status::ok)
                return false;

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

        bool krnl_bridge_release_all(void *) noexcept {
            if (!g_vmm)
                return true;
            /* hv-design.md §5.1 strict phase boundaries:
             * Phase 1: quiesce & revoke PCI/DMA (must fully clear before touching vCPUs/hvmem). */
            if (!detail_rt::krnl_revoke_guest_pci_devices(1u))
                return false;

            /* Phase 2: destroy all vCPUs, then all hwcpus (must fully clear before bus/RAM/hvmem). */
            while (g_rt.vcpu_count > 0u) {
                const uint32_t id = g_rt.vcpu_count - 1u;
                if (!g_vmm->destroy_cpu(id))
                    return false;
                --g_rt.vcpu_count;
            }
            while (g_rt.hwcpu_count > 0u && g_hvmem) {
                const uint32_t id = g_rt.hwcpu_count - 1u;
                if (g_hwcpus[id]) {
                    if (g_hwcpus[id]->cpu().nested_l2_active() &&
                        g_hwcpus[id]->cpu().drain_nested_l2() != hv_status::ok) {
                        return false;
                    }
#ifdef SYLE_NESTED_VMX
                    if (!detail_rt::krnl_nested_clear_vcpu_l2_vmcs(id, g_hwcpus[id]->cpu()))
                        return false;
#endif
                    if (hv::destroy_cpu(*g_hwcpus[id], *g_hvmem) != hv_status::ok)
                        return false;
                    g_hwcpus[id]->~hvcpu_slot();
                    g_hwcpus[id] = nullptr;
                }
                --g_rt.hwcpu_count;
            }
            if (g_rt.hwcpu_count != 0u)
                return false;

            /* Phase 3: close virtual bus devices, unmap Guest RAM, destroy hvmem, then free RAM grants. */
            bool ok = true;
            if (g_rt.uart_registered || g_rt.fw_stubs_registered || g_rt.fw_cfg_registered ||
                g_rt.virtio_disk_registered || g_rt.pci_cfg_registered || g_rt.display_mmio_registered) {
                if (g_vmm->bus_devs().try_close_all()) {
                    g_rt.uart_registered = false;
                    g_rt.fw_stubs_registered = false;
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
            for (auto &u : g_rt.ap_step_unconfirmed)
                u = false;
            g_rt.current_step_vcpu = 0u;
            g_rt.full_pc_acpi = false;
            g_rt.fw_cfg_acpi_ready = false;
            g_rt.fw_cfg_smp_ready = false;
            g_rt.fw_cfg_acpi_tables_size = 0u;
            g_rt.fw_cfg_smp_tables_size = 0u;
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
                        g_rt.fw_mapped = false;
                        g_rt.high_mapped = false;
                        g_rt.low_mapped = false;
                    } else {
                        ok = false;
                        mem_closed = false;
                    }
                } else {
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
                    if (!g_rt.fw_mapped && !g_rt.high_mapped && !g_rt.low_mapped && !mem->closed()) {
                        if (!mem->try_close())
                            ok = false;
                    }
                    mem_closed = mem->closed();
                }
            }
            if (mem_closed && !g_rt.fw_mapped && !g_rt.high_mapped && !g_rt.low_mapped) {
                bool detached = true;
                if (g_vmm->memory()) {
                    detached = g_vmm->detach_memory(&g_umach);
                    if (detached)
                        g_rt.hvmem_ready = false;
                    else
                        ok = false;
                }
                if (detached && g_hvmem && (g_rt.hvmem_held || g_rt.hvmem_ready)) {
                    g_hvmem->revoke_mmu();
                    if (g_hvmem->close_managed() == hv_status::ok &&
                        g_hvmem->release_managed(g_vmm->arch()) == hv_status::ok) {
                        g_rt.hvmem_held = false;
                        g_rt.hvmem_ready = false;
                    } else {
                        ok = false;
                    }
                }
            }
            if (!g_rt.hvmem_held && !g_rt.hvmem_ready) {
                if (!g_rt.fw_mapped && g_rt.fw_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.fw_grant);
                if (!g_rt.high_mapped && g_rt.high_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.high_grant);
                if (!g_rt.low_mapped && g_rt.low_grant.id != 0)
                    (void)g_vmm->mem().try_free(1u, g_rt.low_grant);
                /* Always reap & verify per-VM quarantined RAM grants on single-VM REAP/DESTROY retry. */
                if (!g_vmm->mem().reap(1u) || g_vmm->mem().has_retained(1u) ||
                    g_rt.fw_grant.id != 0 || g_rt.high_grant.id != 0 || g_rt.low_grant.id != 0)
                    ok = false;
            }
#ifdef SYLE_NESTED_VMX
            if (!detail_rt::krnl_nested_release_all_l2_vmcs())
                ok = false;
#endif
            if (ok) {
                g_rt.fw_gpa = 0;
                g_rt.next_step_vcpu = 0;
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
            if (!g_vmm || vcpus == 0u || vcpus > detail_rt::kMaxRuntimeVcpus || !ensure_stage2_attached())
                return false;
            auto *mem = g_vmm->memory();
            if (!mem || !g_hvmem)
                return false;

            const uint64_t low_bytes = (bytes > detail_rt::kLowRamLimitBytes) ? detail_rt::kLowRamLimitBytes : bytes;
            const uint64_t high_bytes =
                (bytes > detail_rt::kLowRamLimitBytes) ? (bytes - detail_rt::kLowRamLimitBytes) : 0u;

            if (!g_vmm->mem().alloc(1u, low_bytes, 0u, g_rt.low_grant))
                return false;
            if (!mem->map_ram(0u, g_rt.low_grant.ext, machine::kPermRwx, machine::kMemTypeWb, true)) {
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
                if (!mem->map_ram(UINT64_C(0x100000000), g_rt.high_grant.ext,
                                  machine::kPermRwx, machine::kMemTypeWb, true)) {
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
                    void *va = paging_phys_to_virt(g_rt.fw_grant.ext.pages[i]);
                    if (!va) {
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    detail_rt::copy_bytes(va, firmware_probe_start + i * 4096u, 4096u);
                }
                if (!mem->map_ram(fw_gpa, g_rt.fw_grant.ext, machine::kPermRx, machine::kMemTypeWb, false)) {
                    if (mem->failed())
                        g_rt.fw_mapped = true;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_gpa = fw_gpa;
                g_rt.fw_mapped = true;
            }
#endif

            if (!mem->pub()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }

            linux_uart_init(&g_rt.uart);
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

            if (g_rt.disk_bound && g_rt.disk_bytes && g_rt.disk_size >= 512u && (g_rt.disk_size % 512u) == 0u) {
                if (!vrt_init(&g_rt.virtio_disk, detail_rt::krnl_vrt_io_ops(), g_rt.disk_bytes, g_rt.disk_size)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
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
                if (!syle_acpi_build_windows_fwcfg(
                        vcpus, g_rt.fw_cfg_acpi_tables, sizeof(g_rt.fw_cfg_acpi_tables),
                        &g_rt.fw_cfg_acpi_tables_size, g_rt.fw_cfg_acpi_loader, sizeof(g_rt.fw_cfg_acpi_loader),
                        g_rt.fw_cfg_acpi_dir, sizeof(g_rt.fw_cfg_acpi_dir))) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_acpi_ready = true;
            } else if (vcpus > 1u) {
                if (!detail_rt::build_minimal_smp_fwcfg(vcpus)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_smp_ready = true;
            }
            const bool has_fb = g_rt.display_bound && g_rt.framebuffer.valid == 1u &&
                                g_rt.framebuffer.base != 0u && g_rt.framebuffer.size != 0u;
            if (g_rt.full_pc_acpi || g_rt.fw_cfg_smp_ready || has_fb) {
                if (!g_vmm->bus_devs().register_pio(0x510u, 12u, &g_rt, &detail_rt::krnl_fwcfg_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.fw_cfg_registered = true;
            }
            if (has_fb) {
                if (!g_vmm->bus_devs().register_mmio(UINT64_C(0xfd000000), g_rt.framebuffer.size,
                                                     &g_rt.framebuffer, &detail_rt::krnl_display_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.display_mmio_registered = true;
            }

            for (uint32_t i = 0; i < vcpus; ++i) {
                g_hwcpus[i] = ::new (g_hwcpu_storage[i]) hvcpu_slot();
                if (g_vmm->arch().make_cpu(*g_hwcpus[i], i, *g_hvmem) != hv_status::ok || !g_hwcpus[i]->active()) {
                    g_hwcpus[i]->~hvcpu_slot();
                    g_hwcpus[i] = nullptr;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                g_rt.hwcpu_count = i + 1u;

                if (!init_vcpu_reset_state(i, g_hwcpus[i]->cpu(), g_rt.nested_mode)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }

                auto *vc = g_vmm->create_cpu(i, g_hwcpus[i]->cpu());
                if (!vc) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                if (g_rt.tsc_khz == 0u)
                    g_rt.tsc_khz = detail_rt::detect_tsc_khz();
                if (g_rt.tsc_origin == 0u)
                    g_rt.tsc_origin = detail_rt::read_tsc();
                vc->set_tsc_khz(g_rt.tsc_khz);
                vc->set_tsc_origin(g_rt.tsc_origin);
                vc->bind_guest_mem_sink({nullptr, detail_rt::krnl_guest_gva_read, detail_rt::krnl_guest_gva_write,
                                         detail_rt::krnl_guest_gva_prepare_write});
#ifdef SYLE_NESTED_VMX
                if (g_rt.nested_mode)
                    detail_rt::krnl_nested_bind_vcpu(i, *vc);
#endif
                g_rt.vcpu_count = i + 1u;
                if (i > 0u)
                    (void)vc->init(i, cpu_role::ap);
            }
            g_rt.next_step_vcpu = 0u;
            (void)g_vmm->bind_clock_sampler(detail_rt::krnl_clock_sample, nullptr, true);
            /* Assign PCI passthrough & VT-d LAST, mirroring §5.1 teardown (PCI/DMA -> vCPUs -> hvmem). */
            if (!detail_rt::krnl_assign_guest_pci_devices()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            return true;
        }

        bool krnl_bridge_quiesce(void *) noexcept {
            g_rt.running = false;
            if (g_vmm) {
                for (uint32_t i = 0; i < g_rt.vcpu_count; ++i) {
                    if (auto *vc = g_vmm->cpu(i))
                        vc->request_stop();
                }
            }
#ifdef SYLE_HOST_SMP
            if (!detail_rt::krnl_drain_all_aps())
                return false;
#endif
            if (g_vmm) {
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
            &g_rt,
            krnl_bridge_quiesce,
            krnl_bridge_flush,
            krnl_bridge_release_all,
            krnl_bridge_assemble,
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

        int umach_prepare(void *, uint64_t argument) {
            if (g_umach.faulted())
                return 1;
#ifdef SYLE_KERNEL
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
            if (!g_vmm || g_rt.vcpu_count == 0u)
                return 1;
            /* Strictly restore all previously authorized PCI passthrough grants on START from STOPPED. */
            if (g_rt.pt_revoked_on_stop && !detail_rt::krnl_restore_stopped_pci_devices())
                return 1;
            detail_rt::krnl_pt_deliver_pending_irqs();
            uint64_t now_ns = 0u;
            if (g_vmm->clock().started() && g_vmm->clock().now_ns(now_ns))
                g_vmm->tick_timers(now_ns);
            uint32_t chosen = g_rt.next_step_vcpu % g_rt.vcpu_count;
            for (uint32_t k = 0; k < g_rt.vcpu_count; ++k) {
                const uint32_t cand = (chosen + k) % g_rt.vcpu_count;
                if (auto *vc = g_vmm->cpu(cand)) {
                    const bool irq_wake = !vc->waiting_sipi() && g_vmm->irq().has_pending(cand);
                    if (!vc->halted() || irq_wake) {
                        chosen = cand;
                        break;
                    }
                }
            }
            const uint32_t self_pcpu = detail_rt::krnl_current_pcpu(nullptr);
            if (g_rt.ap_step_unconfirmed[chosen]) {
#ifdef SYLE_HOST_SMP
                const uint32_t online_chk = detail_rt::krnl_pcpu_count(nullptr);
                const uint32_t pcpu_chk = (online_chk > 1u) ? (chosen % online_chk) : self_pcpu;
                if (pcpu_chk != self_pcpu && pcpu_chk >= 1u && pcpu_chk <= g_rt.host_ap_count &&
                    (pcpu_chk - 1u) < HOST_AP_LIMIT) {
                    if (__atomic_load_n(&g_rt.ap_workers[pcpu_chk - 1u].call_state, __ATOMIC_ACQUIRE) != 0u)
                        return 1;
                }
#endif
                g_rt.ap_step_unconfirmed[chosen] = false;
            }
            g_rt.pending_pio[chosen] = {};
            g_rt.current_step_vcpu = chosen;
            g_rt.running = true;
            g_rt.next_step_vcpu = (chosen + 1u) % g_rt.vcpu_count;
            hv_exit exit{};
            exit_act act = exit_act::fault;
            bool step_retired = false;
            bool timed_out_ap = false;
#ifdef SYLE_HOST_SMP
            const uint32_t online = detail_rt::krnl_pcpu_count(nullptr);
            const uint32_t target_pcpu = (online > 1u) ? (chosen % online) : self_pcpu;
            if (target_pcpu != self_pcpu) {
                if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT) {
                    act = exit_act::fault;
                } else {
                    auto &slot = g_rt.ap_workers[target_pcpu - 1u];
                    if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
                        __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u ||
                        __atomic_load_n(&slot.vmx_failed, __ATOMIC_ACQUIRE) != 0u) {
                        act = exit_act::fault;
                    } else {
                        const auto st = detail_rt::krnl_call_ap_step(target_pcpu, chosen, exit, act);
                        if (st == smp_call_status::ok) {
                            step_retired = true;
                        } else if (st == smp_call_status::timed_out_unconfirmed) {
                            g_rt.ap_step_unconfirmed[chosen] = true;
                            timed_out_ap = true;
                            act = exit_act::fault;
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
            detail_rt::krnl_pt_deliver_pending_irqs();
            if (timed_out_ap)
                return 1;
            auto &pio_done = g_rt.pending_pio[chosen];
            if (act == exit_act::stop) {
                pio_done = {};
                /* SYLE_GUEST_POWERED_OFF may only be published once guest, L2, PCI DMA, and storage are quiescent. */
                if (!g_umach.quiesce() || !g_umach.flush())
                    return 1;
                return SYLE_GUEST_POWERED_OFF;
            }
            if (step_retired && (act == exit_act::cont || act == exit_act::halt)) {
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
                return 0;
            }
            pio_done = {};
            return 1;
#else
            return 0;
#endif
        }

        int umach_stop(void *) {
            if (g_umach.faulted()) {
#ifdef SYLE_KERNEL
                return (krnl_bridge_quiesce(nullptr) && krnl_bridge_flush(nullptr)) ? 0 : 1;
#else
                return 0;
#endif
            }
            return (g_umach.quiesce() && g_umach.flush()) ? 0 : 1;
        }

        int umach_release(void *) {
            g_console.reset();
            return g_umach.reap() ? 0 : 1;
        }

        int umach_acquire(void *) {
#ifdef SYLE_KERNEL
            const bool bsp_was_active = detail_rt::krnl_hv_pcpu_active(0u);
            if (!bsp_was_active &&
                !detail_rt::krnl_hv_pcpu_open(0u))
                return 1;
#ifdef SYLE_HOST_SMP
            bool opened_ap[HOST_AP_LIMIT]{};
            bool ok = true;
            for (uint32_t i = 0; i < g_rt.host_ap_count && i < HOST_AP_LIMIT; ++i) {
                const uint32_t pcpu_id = i + 1u;
                auto &slot = g_rt.ap_workers[i];
                if (__atomic_load_n(&slot.vmx_failed, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u) {
                    ok = false;
                    break;
                }
                if (__atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) != 0u)
                    continue;
                if (detail_rt::krnl_call_ap_open(pcpu_id) != smp_call_status::ok) {
                    ok = false;
                    break;
                }
                opened_ap[i] = true;
            }
            if (!ok) {
                (void)detail_rt::krnl_drain_all_aps();
                for (uint32_t i = 0; i < g_rt.host_ap_count && i < HOST_AP_LIMIT; ++i) {
                    auto &slot = g_rt.ap_workers[i];
                    if (!opened_ap[i] && __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
                        continue;
                    (void)detail_rt::krnl_call_ap_close(i + 1u);
                }
                if (!bsp_was_active)
                    (void)detail_rt::krnl_hv_pcpu_close(0u);
                return 1;
            }
#endif
            return 0;
#else
            return 0;
#endif
        }

        int umach_release_res(void *) {
#ifdef SYLE_KERNEL
            bool ok = detail_rt::krnl_hv_pcpu_close(0u);
#ifdef SYLE_HOST_SMP
            if (!detail_rt::krnl_drain_all_aps())
                ok = false;
            for (uint32_t i = 0; i < g_rt.host_ap_count && i < HOST_AP_LIMIT; ++i) {
                const uint32_t pcpu_id = i + 1u;
                auto &slot = g_rt.ap_workers[i];
                if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
                    __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
                    continue;
                const auto st = detail_rt::krnl_call_ap_close(pcpu_id);
                if (st == smp_call_status::timed_out_unconfirmed) {
                    if (!detail_rt::krnl_drain_all_aps() ||
                        __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) != 0u)
                        ok = false;
                } else if (st != smp_call_status::ok) {
                    ok = false;
                }
            }
#endif
            return ok ? 0 : 1;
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
            umach_prepare,
            umach_start,
            umach_stop,
            umach_release,
            umach_console_send,
            umach_console_recv,
            umach_console_space,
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
    bool start_host_smp(const struct syle_boot_info *boot, const struct host_cpu_topology &topo,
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
        for (uint32_t i = 0; i < ap_count; ++i) {
            g_rt.ap_workers[i] = {};
            g_rt.ap_workers[i].pcpu_id = i + 1u;
            g_rt.ap_workers[i].apic_id = topo.ap_ids[i];
            g_rt.host_ap_ctx_ptrs[i] = &g_rt.ap_workers[i];
        }
        if (!host_ap_prepare(boot, &topo, detail_rt::krnl_ap_worker_entry, g_rt.host_ap_ctx_ptrs, ap_count,
                             g_rt.host_ap_handles)) {
            err_out = "HOST PARALLEL AP PREPARE FAILED";
            return false;
        }
        g_rt.host_bsp_apic = {reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(topo.lapic_base)),
                              topo.x2apic};
        host_apic_init_local(&g_rt.host_bsp_apic);
        g_rt.host_ap_count = ap_count;
        for (uint32_t i = 0; i < ap_count; ++i) {
            g_rt.ap_workers[i].handle = g_rt.host_ap_handles[i];
            if (host_ap_start(g_rt.host_ap_handles[i], &g_rt.host_bsp_apic) != HOST_AP_STARTED) {
                err_out = "HOST PARALLEL AP START FAILED";
                return false;
            }
        }
        g_rt.host_aps_started = true;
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
        if (g_rt.display_bound || !f || f->valid != 1u || f->format > 1u || !f->base || (f->base & 3u) ||
            !f->width || !f->height || f->width > 8192u || f->height > 8192u || f->stride < f->width ||
            f->stride > 8192u || static_cast<uint64_t>(f->stride) * f->height * 4u > f->size ||
            f->base > UINT64_MAX - f->size)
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
    struct host_cpu_topology topo{};
    if (host_smp_discover(boot, &topo) != HOST_TOPOLOGY_OK || topo.enabled_count == 0u) {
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
