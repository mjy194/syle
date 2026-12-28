#include "hv_host_runtime.hpp"

#ifdef SYLE_KERNEL
#include "hv_host_lifetime.hpp"
#include "../hvpp/vmm/cpu_pool.hpp"
#include "../hvpp/hv/vmx/vmx_backend.hpp"
#include "cpu/internal.hpp"
#include "acpi/acpi.hpp"
#include "../include/krnl/mem.hpp"
extern "C" {
#include "../include/syle/host_context.h"
#include "devices/virtio_blk/ata_pio.h"
#include "boot/second_disk.h"
}

#include <cstddef>
#include <new>

namespace syle::mach {

#ifdef SYLE_KERNEL
    namespace detail_rt {
        static_assert(umach_kernel_runtime::kEntryCtxBytes >= syle::vmx::backend::kNativeEntryCtxBytes,
                      "kEntryCtxBytes too small for VMX native entry context");

        constinit umach_kernel_runtime g_rt{};
        constinit uint64_t primary_pages[kMaxGuestPages]{};
        alignas(domain) constinit std::byte roots[kMachineCount][sizeof(domain)]{};
        static_assert(kMaxRuntimeVcpus <= domain::kMaxCpus);
        alignas(umach_kernel_runtime) constinit std::byte peer_storage[kMachineCount - 1][sizeof(umach_kernel_runtime)]{};
        constinit umach_kernel_runtime *machines[kMachineCount]{&g_rt};
        constexpr uint64_t second_ram = UINT64_C(128) << 20;
        constinit uint64_t peer_pages[kMachineCount - 1][second_ram / 4096 + 2048]{};
        static_assert(kMachineCount == cpu_pool::slots);
        constinit syle_runtime_profile profile{};
        constinit unsigned widths[kMachineCount]{};
        constinit unsigned affinity[kMachineCount]{};
        constinit bool migration_failed[kMachineCount]{};
        constinit umach_kernel_runtime *worker_guest[kMaxHostPcpus]{};

        // Only the BSP runs management callbacks. Worker bindings are
        // published before submission and retained until confirmed join.
        constinit umach_kernel_runtime *bsp_guest = &g_rt;
        umach_kernel_runtime &runtime() noexcept {
            if (profile.slots == 1) return g_rt;
            const auto core = krnl_current_pcpu(nullptr);
            if (core && core < kMaxHostPcpus && worker_guest[core]) return *worker_guest[core];
            if (core != 0) __builtin_trap();
            return *bsp_guest;
        }
        class execution_scope final {
          public:
            explicit execution_scope([[maybe_unused]] umach_kernel_runtime &rt) noexcept {
                if (krnl_current_pcpu(nullptr) == 0) {
                    previous = bsp_guest;
                    bsp_guest = &rt;
                } else if (&rt != &runtime()) __builtin_trap();
            }
            ~execution_scope() noexcept { if (previous) bsp_guest = previous; }
          private:
            umach_kernel_runtime *previous{};
        };

        namespace {
            uint64_t krnl_sg_alloc_page(void *) {
                const uint64_t pa = krnl::mem::alloc();
                if (!pa)
                    return 0;
                void *va = krnl::mem::view(pa).get();
                if (!va) {
                    (void)krnl::mem::free(pa);
                    return 0;
                }
                zero_page(va);
                return pa;
            }

            bool krnl_sg_free_page(void *, uint64_t pa) {
                return !pa || krnl::mem::free(pa);
            }

            void *krnl_sg_phys_to_virt(void *, uint64_t pa) {
                return krnl::mem::view(pa).get();
            }

            bool krnl_sg_page_rw_wb(void *, uint64_t pa) {
                return krnl::mem::pgt::is_wb(krnl::mem::hpa{pa});
            }

            constexpr ::vmx_memory_ops kKernelVmxMemoryOps{
                nullptr, krnl_sg_alloc_page, krnl_sg_free_page, krnl_sg_phys_to_virt, krnl_sg_page_rw_wb,
            };
        }  // namespace

        bool krnl_hv_pcpu_active(uint32_t pcpu_id) noexcept {
            return syle::vmx::backend::native_pcpu_active(pcpu_id);
        }

        bool krnl_hv_pcpu_open(uint32_t pcpu_id) noexcept {
            entry_observer observer = nullptr;
#ifdef SYLE_PERF
            observer = [](void *ctx, uint32_t id, entry_phase phase, uint32_t code) noexcept {
                if (!ctx || id >= kMaxRuntimeVcpus) return;
                auto &owner = *static_cast<umach_kernel_runtime *>(ctx);
                owner.timings().cpus[id].mark(phase, code, phase == entry_phase::confirmed_exit ? 0 : perf::stamp());
            };
#endif
            return syle::vmx::backend::open_native_pcpu(pcpu_id, kKernelVmxMemoryOps, observer) == hv_status::ok;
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
        using detail_rt::g_rt;
        using detail_rt::g_host;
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
            auto &rt = detail_rt::runtime();
            if (!rt.manager)
                return false;
            if (!rt.manager->arch().is_ready()) {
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
#ifdef SYLE_PERF
                hops.smp.ctx = &rt;
#endif
                hops.has_iommu = !rt.index && detail_rt::krnl_host_has_iommu();
                if (rt.manager->init_hv_backend<syle::vmx::backend>(hops) != hv_status::ok)
                    return false;
                if (!rt.index) {
                    (void)rt.manager->dev().bind_backend(detail_rt::krnl_dev_backend_ops(), nullptr);
                    detail_rt::krnl_scan_and_register_pci();
                }
            }
            if (!rt.mem_backend_bound) {
                if (!rt.manager->mem().bind_backend(detail_rt::krnl_mem_backend_ops(), &rt))
                    return false;
                rt.mem_backend_bound = true;
            }
            if (rt.manager->memory())
                return true;

            auto release_held_stage2 = [&]() noexcept -> bool {
                if (!rt.slat_held)
                    return true;
                if (!rt.root || rt.root->close() != hv_status::ok)
                    return false;
                rt.slat_held = false;
                rt.slat_ready = false;
                return true;
            };

            if (rt.slat_held && !release_held_stage2())
                return false;
            if (!rt.root)
                rt.root = ::new (detail_rt::roots[rt.index]) domain();
            hv_cpu_controls ctrl{};
            ctrl.intercept_io = true;
            ctrl.intercept_hlt = true;
            ctrl.intercept_cpuid = true;
            ctrl.intercept_msr = true;
            ctrl.enable_nested = rt.nested_mode;
            if (rt.manager->arch().create_domain(*rt.root, ctrl) != hv_status::ok)
                return false;
            rt.slat_held = true;
            if (rt.root->init_slat(detail_rt::detect_phys_addr_bits(), rt.ept.tables(),
                                   detail_rt::krnl_stage2_control_ops(), rt.manager->mem().policy(rt.index + 1u)) != hv_status::ok) {
                (void)release_held_stage2();
                return false;
            }
            memory_binding_hooks hooks{};
            hooks.tag = &rt.machine;
            hooks.context = &rt;
            hooks.on_unbind = detail_rt::krnl_mem_on_unbind;
            hooks.on_destroy = detail_rt::krnl_mem_on_destroy;
            hooks.domain = rt.root;
            if (!rt.manager->attach_memory({}, &rt.machine, &detail_rt::krnl_mem_service(), hooks, &rt.mem_provider)) {
                (void)release_held_stage2();
                return false;
            }
            rt.slat_ready = true;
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
            auto &rt = detail_rt::runtime();
            return vcpu_id < detail_rt::kMaxRuntimeVcpus && init_reset_frame(hw, rt.entry_ctxs[vcpu_id]);
        }

        constinit detail_rt::resident_round<vm::parallel_round> rounds[detail_rt::kMachineCount]{};

#ifdef SYLE_DOMAIN_PROBE
#include "domain-probe.inc"
#endif

        bool drain_steps() noexcept {
            auto &rt = detail_rt::runtime();
            return rounds[rt.index].drain(rt.running, [&]() noexcept {
                __atomic_store_n(&rt.par_stop, 1u, __ATOMIC_RELEASE);
                return detail_rt::drain_step_workers(detail_rt::krnl_drain_all_aps);
            });
        }

#ifdef SYLE_PERF
        void finish_timings(detail_rt::umach_kernel_runtime &rt) noexcept;

        bool publish_joined_timings(unsigned mask) noexcept {
            return detail_rt::perf::publish_wave(detail_rt::machines, rounds, mask,
                detail_rt::krnl_host_now_ns(nullptr), detail_rt::krnl_host_tsc_khz(nullptr));
        }
#endif

        bool krnl_bridge_release_all(void *) noexcept {
            auto &rt = detail_rt::runtime();
            if (!rt.manager)
                return true;
            if (!drain_steps())
                return false;
#ifdef SYLE_PERF
            finish_timings(rt);
#endif
            /* hv-design.md §5.1 strict phase boundaries:
             * Phase 1: quiesce & revoke PCI/DMA (must fully clear before touching vCPUs/slat). */
            if (!rt.index && !detail_rt::krnl_revoke_guest_pci_devices(1u))
                return false;
#ifdef SYLE_DOMAIN_PROBE
            if (!probe::finish()) return false;
#endif

            /* Phase 2: destroy all vCPUs, then all hwcpus (must fully clear before bus/RAM/slat). */
            while (rt.vcpu_count > 0u) {
                const uint32_t id = rt.vcpu_count - 1u;
                if (!rt.manager->destroy_cpu(id))
                    return false;
                --rt.vcpu_count;
            }
            while (rt.hwcpu_count > 0u && rt.root) {
                const uint32_t id = rt.hwcpu_count - 1u;
                auto *hw = rt.root->get_vp(id);
                if (!hw)
                    return false;
                if (hw->nested_l2_active() && hw->drain_nested_l2() != hv_status::ok)
                    return false;
#ifdef SYLE_NESTED_VMX
                if (!detail_rt::krnl_nested_clear_vcpu_l2_vmcs(id, *hw))
                    return false;
#endif
                if (rt.root->destroy_vp(id) != hv_status::ok)
                    return false;
                --rt.hwcpu_count;
            }
            if (rt.hwcpu_count != 0u)
                return false;

            /* Phase 3: close virtual bus devices, unmap Guest RAM, destroy slat, then free RAM grants. */
            bool ok = true;
            if (rt.uart_registered || rt.fw_stubs_registered || rt.pc_fw_registered || rt.fw_cfg_registered ||
                rt.virtio_disk_registered || rt.pci_cfg_registered || rt.display_mmio_registered) {
                // Retire the firmware's own PIO/MMIO receipts before the bus drops
                // its routes. Otherwise reset() refuses and the next CREATE fails.
                if (rt.pc_fw_registered)
                    rt.pc_fw.unregister_from(rt.manager->bus_devs());
                if (rt.manager->bus_devs().try_close_all()) {
                    rt.uart_registered = false;
                    rt.fw_stubs_registered = false;
                    rt.pc_fw_registered = false;
                    rt.pc_fw.reset();
                    rt.fw_cfg_registered = false;
                    rt.fw_cfg_selector = 0u;
                    rt.fw_cfg_cursor = 0u;
                    rt.fw_cfg_dma_hi = 0u;
                    rt.virtio_disk_registered = false;
                    rt.virtio_pio_mapped = false;
                    rt.virtio_pio_base = 0xc000u;
                    rt.pci_cfg_registered = false;
                    rt.display_mmio_registered = false;
                } else {
                    ok = false;
                }
            }
            rt.uart_staged = {};
            rt.uart_stage_active = false;
            rt.pci_cfg_addr_staged = 0u;
            rt.pci_cfg_addr_stage_active = false;
            for (auto &p : rt.pending_pio)
                p = {};
            rt.current_step_vcpu = 0u;
            rt.full_pc_acpi = false;
            rt.fw_cfg_acpi_ready = false;
            rt.fw_cfg_smp_ready = false;
            rt.fw_cfg_acpi_tables_size = 0u;
            rt.fw_cfg_smp_tables_size = 0u;
            rt.perf = {};
            if (rt.ramfb_active) {
                detail_rt::krnl_display_clear_host();
                rt.ramfb_active = false;
                rt.ramfb_addr = 0u;
                rt.last_ramfb_present_ns = 0u;
            }
            if (!host_block_close(&rt.boot_store))
                ok = false;

            bool mem_closed = true;
            if (auto *mem = rt.manager->memory()) {
                if (mem->failed()) {
                    if (mem->try_close()) {
                        rt.vars_mapped = false;
                        rt.fw_mapped = false;
                        rt.high_mapped = false;
                        rt.low_mapped = false;
                    } else {
                        ok = false;
                        mem_closed = false;
                    }
                } else {
                    if (rt.vars_mapped) {
                        if (mem->unmap(rt.vars_gpa))
                            rt.vars_mapped = false;
                        else
                            ok = false;
                    }
                    if (rt.fw_mapped) {
                        if (mem->unmap(rt.fw_gpa))
                            rt.fw_mapped = false;
                        else
                            ok = false;
                    }
                    if (rt.high_mapped) {
                        if (mem->unmap(UINT64_C(0x100000000)))
                            rt.high_mapped = false;
                        else
                            ok = false;
                    }
                    if (rt.low_mapped) {
                        if (mem->unmap(0u))
                            rt.low_mapped = false;
                        else
                            ok = false;
                    }
                    if (!rt.vars_mapped && !rt.fw_mapped && !rt.high_mapped && !rt.low_mapped &&
                        !mem->closed()) {
                        if (!mem->try_close())
                            ok = false;
                    }
                    mem_closed = mem->closed();
                }
            }
            if (mem_closed && !rt.vars_mapped && !rt.fw_mapped && !rt.high_mapped && !rt.low_mapped) {
                bool detached = true;
                if (rt.manager->memory()) {
                    detached = rt.manager->detach_memory(&rt.machine);
                    if (detached)
                        rt.slat_ready = false;
                    else
                        ok = false;
                }
                if (detached && (rt.slat_held || rt.slat_ready)) {
                    if (rt.root && rt.root->close() == hv_status::ok) {
                        rt.slat_held = false;
                        rt.slat_ready = false;
                    } else {
                        ok = false;
                    }
                }
            }
            if (!rt.slat_held && !rt.slat_ready) {
                if (!rt.vars_mapped && rt.vars_grant.id != 0)
                    (void)rt.manager->mem().try_free(rt.index + 1u, rt.vars_grant);
                if (!rt.fw_mapped && rt.fw_grant.id != 0)
                    (void)rt.manager->mem().try_free(rt.index + 1u, rt.fw_grant);
                if (!rt.high_mapped && rt.high_grant.id != 0)
                    (void)rt.manager->mem().try_free(rt.index + 1u, rt.high_grant);
                if (!rt.low_mapped && rt.low_grant.id != 0)
                    (void)rt.manager->mem().try_free(rt.index + 1u, rt.low_grant);
                /* Always reap & verify per-VM quarantined RAM grants on single-VM REAP/DESTROY retry. */
                if (!rt.manager->mem().reap(rt.index + 1u) || rt.manager->mem().has_retained(rt.index + 1u) || rt.vars_grant.id != 0 ||
                    rt.fw_grant.id != 0 || rt.high_grant.id != 0 || rt.low_grant.id != 0)
                    ok = false;
            }
#ifdef SYLE_NESTED_VMX
            if (!detail_rt::krnl_nested_release_all_l2_vmcs())
                ok = false;
#endif
            if (!detail_rt::krnl_retry_guest_pages(rt)) ok = false;
            if (ok) {
                const uint64_t pages_after = krnl::mem::used();
                if (rt.pages_baseline_valid) {
                    log_text("FMG.RELEASE generation=");
                    log_hex(rt.generation);
                    log_text(" pages_baseline=");
                    log_hex(rt.pages_baseline);
                    log_text(" pages_after=");
                    log_hex(pages_after);
                    log_text(" vmx_active=");
                    log_hex(rt.running ? 1u : 0u);
                    log_text(" vmxon=");
                    log_hex(rt.vcpu_count);
                    log_text(" vmcs=");
                    log_hex(rt.hwcpu_count);
                    log_text(" ept_released=");
                    log_hex((!rt.slat_held && !rt.slat_ready) ? 1u : 0u);
                    log_text(" adapter_revoked=");
                    log_hex((!rt.virtio_disk_registered && !rt.pc_fw_registered) ? 1u : 0u);
                    rt.pages_baseline_valid = false;
                }
                rt.vars_gpa = 0;
                rt.fw_gpa = 0;
                rt.nested_mode = false;
                rt.running = false;
                for (uint32_t i = 0u; i < devmgr::kMaxGuestSlots; ++i)
                    rt.pt_stopped_states[i] = {};
                rt.pt_stopped_count = 0u;
                rt.pt_revoked_on_stop = false;
            }
            return ok;
        }

        bool krnl_bridge_assemble(void *, uint64_t bytes, uint32_t vcpus, acpi mode) noexcept {
            auto &rt = detail_rt::runtime();
            if (!rt.manager || vcpus == 0u || vcpus > detail_rt::kMaxRuntimeVcpus)
                return false;
            rt.pages_baseline = krnl::mem::used();
            rt.pages_baseline_valid = true;
            ++rt.generation;
#ifdef SYLE_PERF
            rt.timings().reset(vcpus);
#endif
            if (!ensure_stage2_attached())
                return false;
            auto *mem = rt.manager->memory();
            if (!mem || !rt.root || rt.manager->owner_domain() != rt.root)
                return false;

            const uint64_t low_bytes = (bytes > detail_rt::kLowRamLimitBytes) ? detail_rt::kLowRamLimitBytes : bytes;
            const uint64_t high_bytes =
                (bytes > detail_rt::kLowRamLimitBytes) ? (bytes - detail_rt::kLowRamLimitBytes) : 0u;

            if (!rt.manager->mem().alloc(rt.index + 1u, low_bytes, 0u, rt.low_grant))
                return false;
            if (!rt.manager->mem().authorize(rt.index + 1u, rt.low_grant, 0u, machine::kPermRwx, machine::kMemTypeWb) ||
                !mem->map_ram(0u, rt.low_grant.ext, machine::kPermRwx, machine::kMemTypeWb, true)) {
                if (mem->failed())
                    rt.low_mapped = true;
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            rt.low_mapped = true;

            if (high_bytes > 0u) {
                if (!rt.manager->mem().alloc(rt.index + 1u, high_bytes, 0u, rt.high_grant)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                if (!rt.manager->mem().authorize(rt.index + 1u, rt.high_grant, UINT64_C(0x100000000), machine::kPermRwx,
                                            machine::kMemTypeWb) ||
                    !mem->map_ram(UINT64_C(0x100000000), rt.high_grant.ext, machine::kPermRwx, machine::kMemTypeWb,
                                  true)) {
                    if (mem->failed())
                        rt.high_mapped = true;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.high_mapped = true;
            }

#ifdef SYLE_UEFI_ROM_EMBEDDED
            const size_t fw_sz = static_cast<size_t>(firmware_probe_end - firmware_probe_start);
            if (fw_sz > 0 && (fw_sz & 4095u) == 0 && fw_sz <= UINT64_C(0x100000000)) {
                const uint64_t fw_gpa = UINT64_C(0x100000000) - static_cast<uint64_t>(fw_sz);
                if (!rt.manager->mem().alloc(rt.index + 1u, static_cast<uint64_t>(fw_sz), 0u, rt.fw_grant)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                const size_t fw_pages = fw_sz / 4096u;
                for (size_t i = 0; i < fw_pages; ++i) {
                    void *va = krnl::mem::view(rt.fw_grant.ext.pages[i]).get();
                    if (!va) {
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    detail_rt::copy_bytes(va, firmware_probe_start + i * 4096u, 4096u);
                }
                if (!rt.manager->mem().authorize(rt.index + 1u, rt.fw_grant, fw_gpa, machine::kPermRx, machine::kMemTypeWb) ||
                    !mem->map_ram(fw_gpa, rt.fw_grant.ext, machine::kPermRx, machine::kMemTypeWb, false)) {
                    if (mem->failed())
                        rt.fw_mapped = true;
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.fw_gpa = fw_gpa;
                rt.fw_mapped = true;

                const size_t vars_sz = static_cast<size_t>(firmware_vars_end - firmware_vars_start);
                if (vars_sz > 0 && (vars_sz & 4095u) == 0 && vars_sz <= fw_gpa) {
                    const uint64_t vars_gpa = fw_gpa - static_cast<uint64_t>(vars_sz);
                    if (!rt.manager->mem().alloc(rt.index + 1u, static_cast<uint64_t>(vars_sz), 0u, rt.vars_grant)) {
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    const size_t vars_pages = vars_sz / 4096u;
                    for (size_t i = 0; i < vars_pages; ++i) {
                        void *va = krnl::mem::view(rt.vars_grant.ext.pages[i]).get();
                        if (!va) {
                            (void)krnl_bridge_release_all(nullptr);
                            return false;
                        }
                        detail_rt::copy_bytes(va, firmware_vars_start + i * 4096u, 4096u);
                    }
                    if (!rt.manager->mem().authorize(rt.index + 1u, rt.vars_grant, vars_gpa, machine::kPermRwx, machine::kMemTypeWb) ||
                        !mem->map_ram(vars_gpa, rt.vars_grant.ext, machine::kPermRwx, machine::kMemTypeWb, false)) {
                        if (mem->failed())
                            rt.vars_mapped = true;
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    rt.vars_gpa = vars_gpa;
                    rt.vars_mapped = true;
                }
            }
#endif

            if (!mem->pub()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }

            linux_uart_init(&rt.uart);
            rt.uart.lcr = 3u; /* default 8N1 so early AP/firmware TX before LCR init succeeds */
            rt.uart_staged = {};
            rt.uart_stage_active = false;
            rt.pci_cfg_addr_staged = 0u;
            rt.pci_cfg_addr_stage_active = false;
            if (!rt.manager->bus_devs().register_pio(0x3f8u, 8u, &rt.uart, &detail_rt::krnl_uart_ops())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            rt.uart_registered = true;
            if (!syle::vm_devices::register_firmware_stubs(rt.manager->bus_devs())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            rt.fw_stubs_registered = true;
            if (rt.fw_mapped && rt.fw_gpa != 0u &&
                !syle::vm_devices::register_rom_write_ignore(rt.manager->bus_devs(), rt.fw_gpa,
                                                             UINT64_C(0x100000000) - rt.fw_gpa)) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            auto krnl_ioapic_deliver = [](void *ctx, uint32_t pin, uint32_t dest_apic, bool logical, uint8_t vec,
                                          bool level) noexcept {
                auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(ctx);
                ++rt.perf.irq_ioapic;
                if (pin == 5u)
                    ++rt.perf.disk_irq_attempts;
                rt.perf.irq_last_pin = pin;
                rt.perf.irq_last_vec = vec;
                rt.perf.irq_last_dest = dest_apic;
                rt.perf.irq_last_low = rt.pc_fw.ioapic_last_low();
                rt.perf.irq_last_high = rt.pc_fw.ioapic_last_high();
                if (!rt.manager || rt.vcpu_count == 0u)
                    return;
                const auto mode = level ? vlapic::mode_fixed_level : vlapic::mode_fixed_edge;
                const bool lowest_prio = ((rt.pc_fw.ioapic_last_low() >> 8) & 7u) == 1u;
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
                    for (uint32_t target = 0u; target < rt.vcpu_count; ++target) {
                        auto *vc = rt.manager->cpu(target);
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
                    for (uint32_t target = 0u; target < rt.vcpu_count; ++target) {
                        auto *vc = rt.manager->cpu(target);
                        if (!matches_dest(vc, target))
                            continue;
                        if (vc->apic()->inject(vec, mode))
                            delivered = true;
                    }
                }
                if (!delivered && pin == 5u)
                    ++rt.perf.disk_irq_missed;
                if (!delivered)
                    ++rt.perf.irq_ioapic_fail;
            };
            rt.platform.cpu_count = vcpus;
            rt.pc_fw.init({.platform = rt.platform,
                             .low_ram_bytes = low_bytes,
                             .high_ram_bytes = high_bytes,
                             .vcpu_count = vcpus,
                             .clock_ctx = rt.manager,
                             .now_ns = [](void *ctx) noexcept -> uint64_t {
                                 const auto &clock = static_cast<vmm *>(ctx)->clock();
                                 uint64_t now{};
                                 return clock.started() && clock.now_ns(now) ? now : 0u;
                             },
                             .irq_ctx = &rt,
                             .ioapic_deliver = +krnl_ioapic_deliver});
            if (!rt.pc_fw.register_on(rt.manager->bus_devs())) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            rt.pc_fw_registered = true;

#ifdef SYLE_UEFI_ROM_EMBEDDED
            if ((rt.index == 1 && !host_second_disk_bind(&rt.boot_store)) ||
                (rt.index == 2 && !host_third_disk_bind(&rt.boot_store))) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
#endif
            if (!rt.index && rt.boot_store.store.sectors == 0u) {
                if (SYLE_PLATFORM_BLOCK_TRANSPORT != HOST_BLOCK_NONE) {
                    (void)host_block_bind(&rt.boot_store);
                } else {
                    uint64_t ata_sectors = 0u;
                    if (syle_ata_probe_kvm_sectors(&ata_sectors)) {
                        const struct host_block_policy ata_pol = {
                            HOST_BLOCK_ATA, HOST_BLOCK_WHOLE, 0x28u, 0u, ata_sectors, 0u, 0u, 0u, 0u, true,
                        };
                        (void)host_block_bind_selected(&rt.boot_store, &ata_pol);
                    }
                }
            }
            bool virtio_ready = false;
            if (rt.boot_store.store.sectors > 0u && rt.boot_store.store.read && rt.boot_store.store.write &&
                rt.boot_store.store.flush) {
                struct vro_block_ops blk_ops = {
                    rt.boot_store.store.ctx,
                    rt.boot_store.store.sectors,
                    rt.boot_store.store.read,
                    rt.boot_store.store.write,
                    rt.boot_store.store.flush,
                    rt.boot_store.store.batch ? rt.boot_store.store.batch->sectors : 0u,
                    rt.boot_store.store.batch ? rt.boot_store.store.batch->transfer : nullptr,
                    rt.boot_store.store.batch ? rt.boot_store.store.batch->bytes : nullptr,
                };
#ifdef SYLE_PERF
                detail_rt::time_block_ops(rt, blk_ops);
#endif
                if (!vrt_init_rw(&rt.virtio_disk, detail_rt::krnl_vrt_io_ops(), blk_ops)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                virtio_ready = true;
            } else if (rt.disk_bound && rt.disk_bytes && rt.disk_size >= 512u && (rt.disk_size % 512u) == 0u) {
                if (!vrt_init(&rt.virtio_disk, detail_rt::krnl_vrt_io_ops(), rt.disk_bytes, rt.disk_size)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                virtio_ready = true;
            }
            if (virtio_ready) {
                rt.virtio_disk.bar = 0xc000u;
                rt.virtio_disk.command = 0x5u;
                if (!rt.pci_cfg_registered) {
                    if (!rt.manager->bus_devs().register_pio(0xcf8u, 4u, &rt, &detail_rt::krnl_pci_cfg_ops()) ||
                        !rt.manager->bus_devs().register_pio(0xcfcu, 4u, &rt, &detail_rt::krnl_pci_cfg_data_ops())) {
                        (void)rt.manager->bus_devs().unregister_pio(0xcf8u, 4u, &rt);
                        (void)krnl_bridge_release_all(nullptr);
                        return false;
                    }
                    rt.pci_cfg_registered = true;
                }
                rt.virtio_pio_base = 0xc000u;
                if (!rt.manager->bus_devs().register_pio(rt.virtio_pio_base, 64u, &rt.virtio_disk,
                                                    &detail_rt::krnl_virtio_blk_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.virtio_pio_mapped = true;
                rt.virtio_disk_registered = true;
            }

            rt.full_pc_acpi = (mode == acpi::full);
            rt.fw_cfg_acpi_ready = false;
            rt.fw_cfg_smp_ready = false;
            rt.fw_cfg_acpi_tables_size = 0u;
            rt.fw_cfg_smp_tables_size = 0u;
            rt.fw_cfg_cpu_count_le[0] = static_cast<uint8_t>(vcpus & 0xffu);
            rt.fw_cfg_cpu_count_le[1] = static_cast<uint8_t>((vcpus >> 8) & 0xffu);
            for (unsigned k = 0u; k < 8u; ++k)
                rt.fw_cfg_ram_size_le[k] = static_cast<uint8_t>((bytes >> (8u * k)) & 0xffu);
            if (rt.full_pc_acpi) {
                syle::vm_devices::acpi_table_layout layout{};
                if (!syle::vm_devices::acpi_builder::build_full_tables(rt.platform, rt.fw_cfg_acpi_tables,
                                                                       sizeof(rt.fw_cfg_acpi_tables), layout) ||
                    !syle::vm_devices::acpi_builder::build_loader(layout, rt.fw_cfg_acpi_loader,
                                                                  sizeof(rt.fw_cfg_acpi_loader)) ||
                    !syle::vm_devices::acpi_builder::build_directory(layout.total_bytes, rt.fw_cfg_acpi_dir,
                                                                     sizeof(rt.fw_cfg_acpi_dir))) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.fw_cfg_acpi_tables_size = layout.total_bytes;
                rt.fw_cfg_acpi_ready = true;
            } else if (vcpus > 1u) {
                if (!detail_rt::build_minimal_smp_fwcfg(vcpus)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.fw_cfg_smp_ready = true;
            }
            const bool has_fb = rt.display_bound && rt.framebuffer.valid == 1u && rt.framebuffer.base != 0u &&
                                rt.framebuffer.size != 0u;
            if (rt.index || rt.full_pc_acpi || rt.fw_cfg_smp_ready || has_fb) {
                if (!rt.manager->bus_devs().register_pio(0x510u, 12u, &rt, &detail_rt::krnl_fwcfg_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.fw_cfg_registered = true;
            }
            if (has_fb) {
                if (!rt.manager->bus_devs().register_mmio(UINT64_C(0xfd000000), rt.framebuffer.size, &rt.framebuffer,
                                                     &detail_rt::krnl_display_ops())) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.display_mmio_registered = true;
            }

            (void)detail_rt::krnl_host_now_ns(nullptr);
            const vm_host_ops vm_ops{
                .clock = {nullptr, detail_rt::krnl_clock_sample, g_host.tsc_origin, g_host.tsc_khz, true},
                .guest_mem = {&rt, detail_rt::krnl_guest_gva_read, detail_rt::krnl_guest_gva_write,
                              detail_rt::krnl_guest_gva_prepare_write},
            };
            if (!rt.manager->bind_vm_host_ops(vm_ops)) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            for (uint32_t i = 0; i < vcpus; ++i) {
                const auto created = rt.root->create_vp(i);
                auto *hw = rt.root->get_vp(i);
                if (hw)
                    rt.hwcpu_count = i + 1u;
                if (created != hv_status::ok || !hw || !init_vcpu_reset_state(i, *hw)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }

                auto *vc = rt.manager->create_cpu(i, *hw);
                if (!vc) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
                rt.vcpu_count = i + 1u;
#ifdef SYLE_NESTED_VMX
                if (rt.nested_mode && !detail_rt::krnl_nested_bind_vcpu(i, *vc)) {
                    (void)krnl_bridge_release_all(nullptr);
                    return false;
                }
#endif
                if (i > 0u)
                    (void)vc->init(i, cpu_role::ap);
                vc->set_logical_count(static_cast<uint8_t>(vcpus));
                if (auto *apic = vc->apic()) {
                    apic->bind_eoi(
                        +[](void *ctx, uint32_t, uint8_t vec, bool) noexcept {
                            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(ctx);
                            if (rt.pc_fw_registered)
                                rt.pc_fw.ioapic_eoi(vec);
                        },
                        &rt);
                }
            }
            /* Assign PCI passthrough & VT-d LAST, mirroring §5.1 teardown (PCI/DMA -> vCPUs -> slat). */
            if (!rt.index && !detail_rt::krnl_assign_guest_pci_devices()) {
                (void)krnl_bridge_release_all(nullptr);
                return false;
            }
            return true;
        }

        bool krnl_bridge_quiesce(void *) noexcept {
            auto &rt = detail_rt::runtime();
            if (rt.manager)
                rt.manager->request_cpu_stop();
            if (!drain_steps())
                return false;
            if (rt.manager) {
                if (!rt.manager->cpu_stop_acknowledged())
                    return false;
                for (uint32_t i = 0; i < rt.vcpu_count; ++i) {
                    bool drained_l2 = false;
                    if (auto *vc = rt.manager->cpu(i); vc && vc->hw() && vc->hw()->nested_l2_active()) {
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
            if (rt.index) return true;
            detail_rt::krnl_snapshot_stopped_pci_devices();
            if (!detail_rt::krnl_revoke_guest_pci_devices(0u))
                return false;
            if (rt.pt_stopped_count > 0u)
                rt.pt_revoked_on_stop = true;
            return true;
        }

        bool krnl_bridge_flush(void *) noexcept {
            auto &rt = detail_rt::runtime();
            if (rt.running || rounds[rt.index].pending())
                return false;
            const bool disk_ok = !(rt.virtio_disk_registered && rt.virtio_disk.failed);
            if (detail_rt::profile.slots == 1) {
                detail_rt::krnl_display_present_ramfb();
                // Multi-VM consoles must stay framed by the Ring3 manager.
                if (rt.uart_registered) {
                    char buf[65];
                    uint8_t byte;
                    for (;;) {
                        size_t n = 0;
                        while (n < sizeof(buf) - 1 && linux_uart_drain(&rt.uart, &byte))
                            buf[n++] = static_cast<char>(byte);
                        if (!n) break;
                        buf[n] = '\0';
                        log_text(buf);
                    }
                }
            }
            const auto &store = rt.boot_store.store;
            const auto ok = disk_ok && (!store.flush || store.flush(store.ctx));
#ifdef SYLE_PERF
            finish_timings(rt);
#endif
            return ok;
        }

        constinit umach::bridge bridges[detail_rt::kMachineCount]{};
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

        constinit console_queue consoles[detail_rt::kMachineCount]{};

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

        // Registration precedes AP startup. Resolve the default and consult
        // the published online count only at CREATE time.
        bool umach_admit_width(const void *context, unsigned requested) noexcept {
            const auto &rt = *static_cast<const detail_rt::umach_kernel_runtime *>(context);
            const auto width = syle_runtime_width(&detail_rt::profile, rt.index, requested,
                                                  detail_rt::krnl_pcpu_count(nullptr));
            return width && width <= detail_rt::kMaxRuntimeVcpus;
        }

        int umach_prepare(void *context, uint64_t argument) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
            if (rt.machine.faulted())
                return 1;
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            const auto &profile = detail_rt::profile;
            const auto requested = argument >> SYLE_GUEST_CREATE_VCPU_SHIFT;
            const auto hosts = detail_rt::krnl_pcpu_count(nullptr);
            const auto vcpus = syle_runtime_width(&profile, rt.index, requested, hosts);
            if (!vcpus || vcpus > detail_rt::kMaxRuntimeVcpus)
                return 1;
            uconf cfg{};
            cfg.vcpus = vcpus;
            cfg.ram_sz = detail_rt::kDefaultGuestRamBytes;
            cfg.nested = (argument & SYLE_GUEST_CREATE_PROFILE_MASK) == SYLE_GUEST_NESTED_BOOT_PROFILE;
            if (profile.menu == 3) cfg.acpi_mode = acpi::full;
#ifdef SYLE_NESTED_EXTENDED_PROFILE
            if (!rt.index) cfg.acpi_mode = acpi::full;
#else
            if (profile.menu != 1) cfg.ram_sz = detail_rt::second_ram;
#endif
            if (rt.index) cfg.ram_sz = detail_rt::second_ram;
            unsigned candidate[detail_rt::kMachineCount]{};
            for (unsigned i = 0; i < profile.slots; ++i) candidate[i] = detail_rt::widths[i];
            candidate[rt.index] = cfg.vcpus;
            const auto bit = 1u << rt.index;
            const auto home = cpu_pool::schedule_runtime(hosts, candidate, bit, bit, 0);
            if (!home.count) return 1;
            rt.nested_mode = cfg.nested;
            if (!rt.machine.bind_bridge(&bridges[rt.index]) || !rt.machine.conf(cfg) || !rt.machine.setup())
                return 1;
            if (!rt.machine.ready()) return 1;
            detail_rt::widths[rt.index] = cfg.vcpus;
            detail_rt::affinity[rt.index] = home.base[rt.index];
            detail_rt::migration_failed[rt.index] = false;
            return 0;
#else
            (void)argument;
            return rt.machine.ready() ? 0 : 1;
#endif
        }

        int umach_start(void *context) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
            if (!rt.machine.ready())
                return 1;
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            if (!rt.manager || rt.vcpu_count == 0u || rt.running || rounds[rt.index].pending())
                return 1;
            if (detail_rt::migration_failed[rt.index]) return 1;
            /* Strictly restore all previously authorized PCI passthrough grants on START from STOPPED. */
            if (rt.pt_revoked_on_stop && !detail_rt::krnl_restore_stopped_pci_devices())
                return 1;
#ifdef SYLE_DOMAIN_PROBE
            if (!probe::begin()) return 1;
#endif
            const uint64_t batch_start_ns = detail_rt::krnl_host_now_ns(nullptr);
#ifdef SYLE_PERF
            if (!rt.timings().start_ns) rt.timings().start_ns = batch_start_ns;
#endif
            bool has_burst_cpu = false;
            uint32_t burst_cpu = 0u;
            unsigned burst_steps = 0u;
            uint64_t burst_start_ns = batch_start_ns;
            for (unsigned batch_iter = 0u; batch_iter < 256u; ++batch_iter) {
                if (!rt.index) detail_rt::krnl_pt_deliver_pending_irqs();
                if (rt.pc_fw_registered) {
#ifdef SYLE_PERF
                    detail_rt::perf::timer measure{rt.timings().services.poll};
#endif
                    if (auto *bsp = rt.manager->cpu(0u); bsp && bsp->apic()) {
                        for (uint32_t e = rt.pc_fw.take_eoi_count(); e > 0u; --e)
                            bsp->apic()->eoi();
                    }
                    rt.pc_fw.poll_pit0();
                    rt.pc_fw.poll_hpet();
                    if (rt.uart_registered) {
                        if (rt.uart.rc > 0u)
                            (void)linux_uart_tick(&rt.uart, 1u);
                        rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&rt.uart));
                    }
                    if (rt.virtio_disk_registered)
                        rt.pc_fw.set_irq_level(5u,
                                                 !(rt.virtio_disk.command & 0x400u) && rt.virtio_disk.isr != 0u);
                    if (rt.pc_fw.has_pending_irq() && !rt.manager->irq().has_pending(0u)) {
                        if (auto *bsp = rt.manager->cpu(0u); bsp && bsp->hw()) {
                            hv_gprs bsp_regs{};
                            if (bsp->hw()->get_regs(bsp_regs) == hv_status::ok &&
                                (bsp_regs.rflags & UINT64_C(0x200)) != 0u) {
                                uint8_t pic_vec = 0u;
                                auto *apic0 = bsp->apic();
                                if (apic0 && rt.pc_fw.pop_irq(pic_vec, apic0)) {
                                    ++rt.perf.irq_pic;
                                    rt.perf.irq_last_vec = pic_vec;
                                    rt.perf.irq_last_dest = 0u;
                                } else {
                                    ++rt.perf.irq_pic_fail;
                                }
                            } else {
                                (void)bsp->hw()->request_irq_window(true);
                            }
                        }
                    }
                }
                {
                    auto &g_round = rounds[rt.index];
                    const uint32_t base = detail_rt::affinity[rt.index];
                    const uint32_t online_par = detail_rt::krnl_pcpu_count(nullptr);
                    if (rt.vcpu_count > 1u && rt.vcpu_count <= 32u && online_par >= base + rt.vcpu_count &&
                        rt.manager->operational()) {
                        uint32_t all_online_mask = 0u;
                        unsigned runnable_count = 0u;
                        for (uint32_t id = 0u; id < rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                            if (!rt.manager->cpu(id))
                                continue;
                            if (id >= 1u) {
                                if (base + id > g_host.host_ap_count || (base + id - 1u) >= HOST_AP_LIMIT)
                                    continue;
                                const auto &slot = g_host.aps[base + id - 1u];
                                if (!krnl::cpu::ap_online(slot.handle) ||
                                    __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
                                    continue;
                            }
                            all_online_mask |= (UINT32_C(1) << id);
                            if (rt.manager->guest_vm().cpu_runnable(id))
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
                            if (rt.perf.window_start_ns == 0u)
                                rt.perf.window_start_ns = round_t0;
                            __atomic_store_n(&rt.par_stop, 0u, __ATOMIC_RELEASE);
                            rt.par_last_poll_ns = round_t0;
                            {
                                auto *round = g_round.begin(rt.manager->guest_vm(), run_mask);
                                if (!round)
                                    return 1;
                                rt.running = true;
                                if (round->status() != hv_status::ok) {
                                    const bool busy = round->status() == hv_status::busy;
                                    g_round.joined();
                                    rt.running = false;
                                    return busy ? 0 : 1;
                                }
                                for (uint32_t id = 1u; id < rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                    if ((run_mask & (UINT32_C(1) << id)) == 0u)
                                        continue;
#ifdef SYLE_PERF
                                    detail_rt::perf::timer dispatch{rt.timings().services.dispatch};
#endif
                                    if (detail_rt::krnl_launch_ap_round_step(base + id, id, round, round_deadline)) {
                                        launched_mask |= (UINT32_C(1) << id);
                                    } else {
                                        any_launch_failed = true;
                                        __atomic_store_n(&rt.par_stop, 1u, __ATOMIC_RELEASE);
                                        break;
                                    }
                                }
                                if (!any_launch_failed && (run_mask & 1u) != 0u) {
                                    par_acts[0] =
                                        detail_rt::krnl_step_cpu_in_round(*round, 0u, base, round_deadline, par_exits[0]);
                                    par_retired[0] = true;
                                }
                                for (uint32_t id = 1u; id < rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                    if ((launched_mask & (UINT32_C(1) << id)) == 0u)
                                        continue;
#ifdef SYLE_PERF
                                    detail_rt::perf::timer join{rt.timings().services.join};
#endif
                                    const auto st = detail_rt::krnl_join_ap_round_step(base + id, par_exits[id], par_acts[id],
                                                                                       par_dts[id]);
                                    if (st == smp_call_status::ok) {
                                        par_retired[id] = true;
                                    } else {
                                        unconfirmed = true;
                                        __atomic_store_n(&rt.par_stop, 1u, __ATOMIC_RELEASE);
                                    }
                                }
                                // Retain all gates and running until STOP/REAP proves every AP idle.
                                if (unconfirmed) {
                                    log_text("AP.JOIN_PENDING slot="); log_hex(rt.index);
                                    return 1;
                                }
                                g_round.joined();
                            }
                            rt.running = false;
                            const uint64_t round_t1 = detail_rt::krnl_host_now_ns(nullptr);
                            if (!rt.index) detail_rt::krnl_pt_deliver_pending_irqs();
                            if (any_launch_failed) {
                                log_text("AP.LAUNCH_FAILED slot="); log_hex(rt.index);
                                return 1;
                            }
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
                            for (uint32_t id = 0u; id < rt.vcpu_count && id < detail_rt::kMaxRuntimeVcpus; ++id) {
                                if ((run_mask & (UINT32_C(1) << id)) == 0u)
                                    continue;
                                if (!par_retired[id])
                                    return 1;
                                const auto comp = detail_rt::classify_step_completion(par_retired[id], par_acts[id]);
                                if (comp == detail_rt::step_completion::power_off ||
                                    (comp == detail_rt::step_completion::publish && rt.pc_fw.poweroff_requested())) {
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
                                if (!rt.machine.quiesce() || !rt.machine.flush())
                                    return 1;
                                return SYLE_GUEST_POWERED_OFF;
                            }
                            if (!rt.index && round_t1 >= rt.perf.window_start_ns + UINT64_C(5000000000)) {
                                auto &pf = rt.perf;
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
                                if (rt.virtio_disk_registered) {
                                    const auto &disk = rt.virtio_disk;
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
                                if (rt.vcpu_count > 2u) {
                                    log_text(" c2=");
                                    log_dec_par(pf.vcpu_steps[2]);
                                }
                                if (rt.vcpu_count > 3u) {
                                    log_text(" c3=");
                                    log_dec_par(pf.vcpu_steps[3]);
                                }
                                log_text("\n");
                                pf = {};
                                pf.window_start_ns = round_t1;
                            }
                            if (rt.ramfb_active && rt.display_bound) {
                                if (rt.last_ramfb_present_ns == 0u || round_t1 < rt.last_ramfb_present_ns ||
                                    (round_t1 - rt.last_ramfb_present_ns) >= UINT64_C(100000000)) {
                                    detail_rt::krnl_display_present_ramfb();
                                    rt.last_ramfb_present_ns = round_t1;
                                }
                            }
                            if ((rt.uart_registered && rt.uart.tc > 0u) ||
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
                uint32_t chosen = 0u;
                if (has_burst_cpu && burst_cpu < rt.vcpu_count) {
                    auto *bvc = rt.manager->cpu(burst_cpu);
                    if (bvc && (!bvc->halted() || (!bvc->waiting_sipi() && rt.manager->irq().has_pending(burst_cpu)))) {
                        chosen = burst_cpu;
                    } else {
                        has_burst_cpu = false;
                        burst_steps = 0u;
                    }
                }
                if (!has_burst_cpu) {
                    const auto selected = rt.manager->next_run_cpu();
                    if (selected.status == hv_status::busy)
                        return 0;  // Boundedly return to the management loop; no CPU dispatched.
                    if (selected.status != hv_status::ok || selected.cpu >= rt.vcpu_count)
                        return 1;
                    chosen = selected.cpu;
                    burst_cpu = chosen;
                    burst_steps = 0u;
                    burst_start_ns = detail_rt::krnl_host_now_ns(nullptr);
                }
                const uint32_t self_pcpu = detail_rt::krnl_current_pcpu(nullptr);
                rt.pending_pio[chosen] = {};
                rt.current_step_vcpu = chosen;
                rt.running = true;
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
                if (rt.perf.window_start_ns == 0u)
                    rt.perf.window_start_ns = step_t0;
                const uint32_t target_pcpu = (detail_rt::affinity[rt.index] + chosen) % detail_rt::krnl_pcpu_count(nullptr);
                if (target_pcpu != self_pcpu) {
                    if (target_pcpu == 0u || target_pcpu > g_host.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT) {
                        act = exit_act::fault;
                    } else {
                        auto &slot = g_host.aps[target_pcpu - 1u];
                        if (!krnl::cpu::ap_online(slot.handle) ||
                            __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u) {
                            act = exit_act::fault;
                        } else {
                            auto &work = rounds[rt.index];
                            if (!work.borrow()) return 1;
#ifdef SYLE_PERF
                            detail_rt::perf::timer remote{rt.timings().services.remote};
#endif
                            const auto st = detail_rt::krnl_call_ap_step(target_pcpu, chosen, exit, act);
                            if (st != smp_call_status::timed_out_unconfirmed) work.joined();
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
                rt.running = false;
#ifdef SYLE_DOMAIN_PROBE
                if (step_retired && !probe::interleave()) return 1;
#endif
                const uint64_t step_t1 = detail_rt::krnl_host_now_ns(nullptr);
                if (step_retired) {
                    auto &pf = rt.perf;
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
                    if (!rt.index && step_t1 >= pf.window_start_ns + UINT64_C(5000000000)) {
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
                        log_dec(rt.pc_fw.hpet_expirations());
                        log_text(",ack=");
                        log_dec(rt.pc_fw.hpet_status_clears());
                        log_text(",rd=");
                        log_dec(rt.pc_fw.hpet_status_reads());
                        log_text(",wr=");
                        log_dec(rt.pc_fw.hpet_status_writes());
                        log_text(",last=");
                        log_dec(rt.pc_fw.hpet_last_status_write());
                        log_text(")");
                        log_text(" vcfg=");
                        log_dec(pf.vrt_cfg);
                        log_text(" lio=");
                        log_dec(pf.last_io_port);
                        log_text(" c0=");
                        log_dec(pf.vcpu_steps[0]);
                        if (rt.vcpu_count > 1u) {
                            log_text(" c1=");
                            log_dec(pf.vcpu_steps[1]);
                        }
                        if (auto *vc0 = rt.manager->cpu(0u); vc0) {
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
                        if (rt.vcpu_count > 1u) {
                            if (auto *vc1 = rt.manager->cpu(1u); vc1) {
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
                        if (auto *vc0 = rt.manager->cpu(0u); vc0 && vc0->hw()) {
                            hv_gprs g0{};
                            if (vc0->hw()->get_regs(g0) == hv_status::ok) {
                                log_text(" r0=");
                                log_hex_inline(g0.rip);
                            }
                        }
                        if (rt.vcpu_count > 1u) {
                            if (auto *vc1 = rt.manager->cpu(1u); vc1 && vc1->hw() && pf.vcpu_steps[1] > 0u) {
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
                if (!rt.index) detail_rt::krnl_pt_deliver_pending_irqs();
                auto &pio_done = rt.pending_pio[chosen];
                const auto completion = detail_rt::classify_step_completion(step_retired, act);
                if (completion == detail_rt::step_completion::retry_no_commit) {
                    pio_done = {};
                    return 0;  // Unentered turn; never publish staged firmware I/O.
                }
                if (completion == detail_rt::step_completion::power_off ||
                    (completion == detail_rt::step_completion::publish && rt.pc_fw.poweroff_requested())) {
                    pio_done = {};
                    /* SYLE_GUEST_POWERED_OFF may only be published once guest, L2, PCI DMA, and storage are quiescent.
                     */
                    if (!rt.machine.quiesce()) {
                        log_text("M2.POWEROFF_QUIESCE_FAILED running=");
                        log_hex(rt.running);
                        log_text(" vcpus=");
                        log_hex(rt.vcpu_count);
                        log_text(" pt_grants=");
                        log_hex(rt.pt_grant_count);
                        log_text(" pt_stopped=");
                        log_hex(rt.pt_stopped_count);
                        log_text(" dma=");
                        log_hex(host_dma_active());
                        log_text("\n");
                        return 1;
                    }
                    if (!rt.machine.flush()) {
                        log_text("M2.POWEROFF_FLUSH_FAILED running=");
                        log_hex(rt.running);
                        log_text(" virtio_failed=");
                        log_hex(rt.virtio_disk.failed);
                        log_text(" disk_pending=");
                        log_hex(rt.boot_store.pending);
                        log_text(" disk_servicing=");
                        log_hex(rt.boot_store.servicing);
                        log_text("\n");
                        return 1;
                    }
                    return SYLE_GUEST_POWERED_OFF;
                }
                if (completion == detail_rt::step_completion::publish) {
                    if (pio_done.has_fwcfg_sel)
                        rt.fw_cfg_selector = pio_done.fwcfg_sel;
                    if (pio_done.has_fwcfg_cursor)
                        rt.fw_cfg_cursor = pio_done.fwcfg_cursor;
                    if (pio_done.has_fwcfg_dma_hi)
                        rt.fw_cfg_dma_hi = pio_done.fwcfg_dma_hi;
                    if (pio_done.has_ramfb) {
                        rt.ramfb_addr = pio_done.ramfb_addr;
                        rt.ramfb_width = pio_done.ramfb_width;
                        rt.ramfb_height = pio_done.ramfb_height;
                        rt.ramfb_stride = pio_done.ramfb_stride;
                        rt.ramfb_active = true;
                    }
                    pio_done = {};
                    if (rt.ramfb_active && rt.display_bound) {
                        const uint64_t present_now = detail_rt::krnl_host_now_ns(nullptr);
                        if (rt.last_ramfb_present_ns == 0u || present_now < rt.last_ramfb_present_ns ||
                            (present_now - rt.last_ramfb_present_ns) >= UINT64_C(100000000)) {
                            detail_rt::krnl_display_present_ramfb();
                            rt.last_ramfb_present_ns = present_now;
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
                    if ((rt.uart_registered && rt.uart.tc > 0u) || act == exit_act::halt ||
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

        int umach_stop(void *context) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            if (rt.machine.faulted())
                return (krnl_bridge_quiesce(nullptr) && krnl_bridge_flush(nullptr)) ? 0 : 1;
            return (rt.machine.quiesce() && rt.machine.flush()) ? 0 : 1;
#else
            if (rt.machine.faulted())
                return 0;
            return (rt.machine.quiesce() && rt.machine.flush()) ? 0 : 1;
#endif
        }

        int umach_release(void *context) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
#endif
            consoles[rt.index].reset();
            return rt.machine.reap() ? 0 : 1;
        }

#ifdef SYLE_KERNEL
        struct session_ops {
            bool online(unsigned id) const noexcept {
                if (id) {
                    const auto &slot = g_host.aps[id - 1u];
                    return krnl::cpu::ap_online(slot.handle);
                }
                return id == 0u;
            }

            bool active(unsigned id) const noexcept {
                if (id)
                    return __atomic_load_n(&g_host.aps[id - 1u].vmx_ready, __ATOMIC_ACQUIRE) != 0u;
                return detail_rt::krnl_hv_pcpu_active(id);
            }

            bool open(unsigned id) const noexcept {
                if (id)
                    return detail_rt::krnl_call_ap_open(id) == smp_call_status::ok;
                return detail_rt::krnl_hv_pcpu_open(id);
            }

            bool close(unsigned id) const noexcept {
                if (id)
                    return detail_rt::krnl_call_ap_close(id) == smp_call_status::ok;
                return detail_rt::krnl_hv_pcpu_close(id);
            }

            bool drain() const noexcept {
                // Session open/close can time out even with no active guest round.
                return drain_steps() && detail_rt::krnl_drain_all_aps();
            }
        };
        constinit detail_rt::session_ownership<HOST_AP_LIMIT + 1u> g_sessions{};
#endif

        struct runtime_executor {
            uint64_t baseline{}, serial{}, parallel{};
            bool held{}, pending{};

            static bool drain(void *ctx) noexcept {
                auto &self = *static_cast<runtime_executor *>(ctx);
                if (self.pending) {
                    host_ctx_guard hctx;
                    if (!hctx.active || !detail_rt::drain_dispatch(detail_rt::krnl_drain_all_aps)) return false;
                    for (auto *rt : detail_rt::machines) {
                        if (!rt) continue;
                        rounds[rt->index].joined();
                        rt->running = false;
                    }
#ifdef SYLE_PERF
                    if (!publish_joined_timings((1u << cpu_pool::slots) - 1u)) return false;
#endif
                }
                self.pending = false;
                return true;
            }

            unsigned turn{};
            uint64_t calls[cpu_pool::slots]{}, migrations{}, shared{};

            static bool execute(void *ctx, unsigned mask, management_step step, void **steps) noexcept {
                auto &self = *static_cast<runtime_executor *>(ctx);
                if (!self.held || self.pending || !step || !steps) return false;
                host_ctx_guard hctx;
                if (!hctx.active) return false;
                unsigned fixed = 0;
                for (auto *rt : detail_rt::machines)
                    if (rt && rt->nested_mode) fixed |= 1u << rt->index;
                const auto hosts = detail_rt::krnl_pcpu_count(nullptr);
                auto plan = cpu_pool::schedule_runtime(hosts, detail_rt::widths, mask, fixed,
                                                       self.turn++, detail_rt::affinity);
                if (!plan.count) return false;
                self.pending = true;
                // Migrate only between joined rounds. START keeps the previous
                // affinity until the domain has resumed admission of turns.
                for (unsigned i = 0; i < cpu_pool::slots; ++i) {
                    if (!(mask & (1u << i))) continue;
                    auto &rt = *detail_rt::machines[i];
                    if (!steps[i] || rt.vcpu_count != detail_rt::widths[i]) return false;
                    if (!rt.manager->running_handle()) plan.base[i] = detail_rt::affinity[i];
                    if (detail_rt::affinity[i] == plan.base[i] || detail_rt::migration_failed[i]) continue;
                    detail_rt::execution_scope selected(rt);
                    for (unsigned id = 0; id < rt.vcpu_count; ++id) {
                        auto *vp = rt.root->get_vp(id);
                        if (vp && vp->bound_pcpu() < 0) continue;
                        if (!vp || rt.nested_mode || rt.manager->guest_vm().migrate_cpu(id, plan.base[i] + id) != hv_status::ok) {
                            detail_rt::migration_failed[i] = true;
                            log_text("POOL.MIGRATION_FAILED slot="); log_hex(i);
                            return false;
                        }
                        ++self.migrations;
                    }
                    detail_rt::affinity[i] = plan.base[i];
                }
                if (plan.count > 1) ++self.shared;
                for (unsigned w = 0; w < plan.count; ++w) {
                    const unsigned wave = plan.wave[w];
                    krnl::cpu::worker_call jobs[cpu_pool::slots]{};
                    unsigned submitted = 0, local = cpu_pool::slots;
                    bool joined = true;
                    for (unsigned i = 0; i < cpu_pool::slots; ++i) {
                        if (!(wave & (1u << i))) continue;
                        const auto base = plan.base[i];
                        for (unsigned id = 0; id < detail_rt::widths[i] && base + id < hosts; ++id)
                            detail_rt::worker_guest[base + id] = detail_rt::machines[i];
                        if (!base) { local = i; continue; }
                        auto &ap = g_host.aps[base - 1u];
                        if (!__atomic_load_n(&ap.vmx_ready, __ATOMIC_ACQUIRE) ||
                            !jobs[i].reserve(ap.handle, step, steps[i])) {
                            joined = false;
                            break;
                        }
                        jobs[i].submit();
                        submitted |= 1u << i;
                    }
                    if (local < cpu_pool::slots && joined) (void)step(steps[local]);
                    for (unsigned i = 0; i < cpu_pool::slots; ++i) {
                        if (!(submitted & (1u << i))) continue;
                        bool result{};
                        if (jobs[i].join(20000000u, result)) jobs[i].release();
                        else joined = false;
                    }
                    if (!joined) return false;
#ifdef SYLE_PERF
                    if (!publish_joined_timings(wave)) return false;
#endif
                    for (unsigned i = 0; i < cpu_pool::slots; ++i) {
                        if (!(wave & (1u << i))) continue;
                        if (detail_rt::machines[i]->running || rounds[i].pending()) return false;
                        ++self.calls[i];
                    }
                    // The M5 protocol counts paired rounds, excluding solo
                    // START and STEP. M6 counts each dispatched wave.
                    if (detail_rt::profile.menu != 2) {
                        if (wave & (wave - 1u)) ++self.parallel;
                        else ++self.serial;
                    }
                }
                if (detail_rt::profile.menu == 2 && mask == 3u) {
                    if (plan.count == 1) ++self.parallel;
                    else ++self.serial;
                }
                self.pending = false;
                return true;
            }
        };
        constinit runtime_executor executor{};

#ifdef SYLE_PERF
        void finish_timings(detail_rt::umach_kernel_runtime &rt) noexcept {
            rt.timings().close_at(detail_rt::krnl_host_now_ns(nullptr), true);
            // pending stays true from before submission until every job joins.
            // Outside dispatch, the BSP management guard has already drained workers.
            if (!executor.pending)
                rt.timings().publish(rt.index, rt.generation, rt.vcpu_count, detail_rt::krnl_host_tsc_khz(nullptr));
        }
#endif

        int umach_acquire(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            session_ops ops;
            unsigned count = 1u;
            count += g_host.host_ap_count;
            if (count > detail_rt::kMaxHostPcpus || executor.held) return 1;
            executor = {};
            executor.baseline = krnl::mem::used();
            if (!g_sessions.acquire(count, ops)) {
                if (!g_sessions.release(ops))
                    log_text("M1.SESSION_ROLLBACK_PENDING\n");
                return 1;
            }
            executor.held = true;
#endif
            return 0;
        }

        int umach_release_res(void *) {
#ifdef SYLE_KERNEL
            host_ctx_guard hctx;
            if (!hctx.active)
                return 1;
            session_ops ops;
            if (!g_sessions.release(ops)) return 1;
            if (executor.held) {
                for (unsigned i = 0; i < detail_rt::krnl_pcpu_count(nullptr); ++i)
                    if (detail_rt::krnl_hv_pcpu_active(i)) return 1;
                if (detail_rt::profile.menu == 3) {
                    log_text("POOL.DISPATCH A="); log_hex(executor.calls[0]);
                    log_text(" B="); log_hex(executor.calls[1]);
                    log_text(" C="); log_hex(executor.calls[2]);
                    log_text(" shared="); log_hex(executor.shared);
                    log_text(" migrated="); log_hex(executor.migrations);
                }
                if (detail_rt::profile.slots > 1) {
                    log_text("MULTI.ROUNDS serial="); log_hex(executor.serial);
                    log_text(" parallel="); log_hex(executor.parallel);
                    log_text("MULTI.DRAIN baseline="); log_hex(executor.baseline);
                    log_text(" after="); log_hex(krnl::mem::used());
                }
                executor.held = false;
            }
            return 0;
#else
            return 0;
#endif
        }

        int umach_console_send(void *context, uint8_t byte) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
            if (!rt.machine.ready())
                return -SYLE_GUEST_EBUSY;
#ifdef SYLE_KERNEL
            if (rt.uart_registered) {
                bool accepted = false;
                if (!linux_uart_receive(&rt.uart, byte, &accepted) || !accepted)
                    return -SYLE_GUEST_EBUSY;
                return 0;
            }
#endif
            if (consoles[rt.index].rx_count >= console_queue::kRxCap)
                return -SYLE_GUEST_EBUSY;
            const size_t tail = (consoles[rt.index].rx_head + consoles[rt.index].rx_count) % console_queue::kRxCap;
            consoles[rt.index].rx[tail] = byte;
            ++consoles[rt.index].rx_count;
            return 0;
        }

        int umach_console_recv(void *context) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
#ifdef SYLE_KERNEL
            if (rt.uart_registered && rt.uart.tc > 0u) {
                uint8_t byte = 0;
                if (linux_uart_drain(&rt.uart, &byte)) {
                    if (rt.pc_fw_registered) rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&rt.uart));
                    return static_cast<int>(byte);
                }
            }
#endif
            if (consoles[rt.index].tx_count == 0u)
                return -SYLE_GUEST_EBUSY;
            const uint8_t byte = consoles[rt.index].tx[consoles[rt.index].tx_head];
            consoles[rt.index].tx_head = (consoles[rt.index].tx_head + 1u) % console_queue::kTxCap;
            --consoles[rt.index].tx_count;
            return static_cast<int>(byte);
        }

        int umach_console_space(void *context) {
            auto &rt = *static_cast<detail_rt::umach_kernel_runtime *>(context);
            detail_rt::execution_scope selected_vm(rt);
#ifdef SYLE_KERNEL
            if (rt.uart_registered) {
                const size_t cap = (rt.uart.fcr & 1u) ? LUART_CAPACITY : 1u;
                return rt.uart.rc < cap ? static_cast<int>(cap - rt.uart.rc) : 0;
            }
#endif
            return static_cast<int>(console_queue::kRxCap - consoles[rt.index].rx_count);
        }
    }  // namespace

    bool install(const syle_runtime_profile &profile) noexcept {
        if (g_installed || !syle_runtime_profile_admitted(&profile))
            return false;
        detail_rt::profile = profile;
        for (unsigned i = 0; i < profile.slots; ++i) detail_rt::widths[i] = profile.widths[i];
        for (auto &console : consoles) console.reset();
        constexpr guest_backend backend{
            umach_prepare,      umach_start,        umach_stop,          umach_release,
            umach_console_send, umach_console_recv, umach_console_space,
        };
        constexpr hv_instance_resources resources{
            umach_acquire,
            umach_release_res,
        };
        const auto configure = [](auto &rt, auto &pages, unsigned index) noexcept {
            rt.index = index;
            rt.guest_pages = pages;
            rt.page_capacity = sizeof(pages) / sizeof(pages[0]);
            bridges[index] = {&rt, krnl_bridge_quiesce, krnl_bridge_flush, krnl_bridge_release_all, krnl_bridge_assemble};
        };
        configure(g_rt, detail_rt::primary_pages, 0);
        g_rt.manager = syle::register_machine(backend, &g_rt, resources, &g_rt, umach_admit_width);
        if (!g_rt.manager) return false;
        constexpr hv_instance_resources shared{
            [](void *) { return executor.held ? 0 : 1; },
            [](void *) { return executor.pending ? 1 : 0; },
        };
        for (unsigned i = 1; i < profile.slots; ++i) {
            auto &peer = *::new (detail_rt::peer_storage[i - 1]) detail_rt::umach_kernel_runtime{};
            detail_rt::machines[i] = &peer;
            configure(peer, detail_rt::peer_pages[i - 1], i);
            if (i == 2) peer.manager = syle::register_tertiary(backend, &peer, shared, &peer, umach_admit_width);
            else
                peer.manager = syle::register_secondary(backend, &peer, shared, &peer, umach_admit_width);
            if (!peer.manager) {
                if (hv_management_exit()) log_text("MULTI.ROLLBACK_PENDING\n");
                return false;
            }
        }
        if (!syle::register_pool_executor(runtime_executor::execute, &executor, runtime_executor::drain)) {
            if (hv_management_exit()) log_text("MULTI.ROLLBACK_PENDING\n");
            return false;
        }
        g_installed = true;
        return true;
    }

#ifdef SYLE_KERNEL
    bool start_host_smp(const struct syle_boot_info *boot, const krnl::cpu::topology &topo,
                        const char *&err_out) noexcept {
        const auto &profile = boot->runtime;
        if (!syle_runtime_profile_admitted(&profile)) {
            err_out = "INVALID RUNTIME PROFILE";
            return false;
        }
        uint32_t n = profile.hosts ? profile.hosts : topo.enabled_count;
        if (n > topo.enabled_count || (profile.hosts && n > detail_rt::kMaxHostPcpus)) {
            err_out = "INSUFFICIENT HOST CPUS";
            return false;
        }
        if (profile.slots > 1) {
            const auto limit = profile.menu == 2 ? 2u : cpu_pool::capacity;
            if (n > limit) n = limit;
            for (unsigned i = 0; i < profile.slots; ++i) {
                if (profile.widths[i] > n) {
                    err_out = "VM WIDTH EXCEEDS ONLINE CPU COUNT";
                    return false;
                }
            }
        }
        if (n > detail_rt::kMaxHostPcpus)
            n = detail_rt::kMaxHostPcpus;
        g_host.host_discovered_pcpus = n;
        __atomic_store_n(&g_host.host_online_pcpus, 1u, __ATOMIC_RELEASE);
        g_host.host_x2apic = topo.x2apic;
        g_host.host_apic_ids[0] = topo.bsp_id;
        for (uint32_t i = 1u; i < n && (i - 1u) < HOST_AP_LIMIT; ++i)
            g_host.host_apic_ids[i] = topo.ap_ids[i - 1u];
        g_host.host_topology_ready = true;

        if (n <= 1u) {
            g_host.host_bsp_apic = krnl::cpu::bind_apic(topo.lapic_base, topo.x2apic);
            if (!krnl::cpu::apic_init_local(g_host.host_bsp_apic)) {
                err_out = "HOST BSP APIC INIT FAILED";
                return false;
            }
            krnl::cpu::register_cores(1u, g_host.host_apic_ids, nullptr, g_host.host_bsp_apic);
            return true;
        }

        uint32_t ap_count = n - 1u;
        if (ap_count > HOST_AP_LIMIT)
            ap_count = HOST_AP_LIMIT;
        krnl::cpu::ap_ref handles[HOST_AP_LIMIT]{};
        if (!krnl::cpu::prepare_workers(*boot, topo, krnl::cpu::wake_mode::poll, ap_count, handles,
                                        detail_rt::krnl_bsp_invept)) {
            err_out = "HOST PARALLEL AP PREPARE FAILED";
            return false;
        }
        g_host.host_bsp_apic = krnl::cpu::bind_apic(topo.lapic_base, topo.x2apic);
        if (!krnl::cpu::apic_init_local(g_host.host_bsp_apic)) {
            err_out = "HOST PARALLEL BSP APIC INIT FAILED";
            return false;
        }
        g_host.host_ap_count = ap_count;
        for (uint32_t i = 0; i < ap_count; ++i) {
            g_host.aps[i].handle = handles[i];
            if (krnl::cpu::start_ap(handles[i], g_host.host_bsp_apic) !=
                krnl::cpu::ap_start_result::started) {
                err_out = "HOST PARALLEL AP START FAILED";
                return false;
            }
            __atomic_store_n(&g_host.host_online_pcpus, i + 2u, __ATOMIC_RELEASE);
        }
        krnl::cpu::register_cores(n, g_host.host_apic_ids, handles, g_host.host_bsp_apic);
        return true;
    }
#endif

#ifdef SYLE_KERNEL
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
    (void)krnl::acpi::init(*boot);
    if (!syle_runtime_profile_admitted(&boot->runtime)) {
        g_firmware_host_start_err = "INVALID RUNTIME PROFILE";
        return false;
    }
    if (boot->runtime.hosts == 1) return true;
    if (!krnl::acpi::ready()) {
        g_firmware_host_start_err = "HOST PARALLEL ACPI RSDP MISSING";
        return false;
    }
    krnl::cpu::topology topo{};
    if (krnl::cpu::discover_topology(*boot, topo) != krnl::cpu::topology_result::ok || topo.enabled_count == 0u) {
        g_firmware_host_start_err = "HOST PARALLEL ACPI TOPOLOGY INVALID";
        return false;
    }
    if (!syle::mach::start_host_smp(boot, topo, g_firmware_host_start_err))
        return false;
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
