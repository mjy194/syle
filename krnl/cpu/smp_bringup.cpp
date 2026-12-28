#include "internal.hpp"
#include "../acpi/acpi.hpp"
#include "../../include/syle/boot.h"
#include "../../include/syle/runtime_profile.h"

namespace krnl::cpu {

    namespace {
        constexpr uint32_t kMaxHostPcpus = HOST_AP_LIMIT + 1u;
        constexpr uint32_t kMaxPoolHosts = 4u;

        constinit uint32_t g_boot_apic_ids[kMaxHostPcpus]{};
        constinit ap_ref g_boot_ap_handles[HOST_AP_LIMIT]{};
        constinit const char *g_host_start_err = "HOST PARALLEL START FAILED";

        bool start_host_smp(const syle_boot_info &boot, const topology &topo, const char *&err_out) noexcept {
            const auto &profile = boot.runtime;
            if (!syle_runtime_profile_admitted(&profile)) {
                err_out = "INVALID RUNTIME PROFILE";
                return false;
            }
            uint32_t n = profile.hosts ? profile.hosts : topo.enabled_count;
            if (n > topo.enabled_count || (profile.hosts && n > kMaxHostPcpus)) {
                err_out = "INSUFFICIENT HOST CPUS";
                return false;
            }
            if (profile.slots > 1u) {
                const uint32_t limit = (profile.menu == 2u) ? 2u : kMaxPoolHosts;
                if (n > limit)
                    n = limit;
                for (unsigned i = 0u; i < profile.slots; ++i) {
                    if (profile.widths[i] > n) {
                        err_out = "VM WIDTH EXCEEDS ONLINE CPU COUNT";
                        return false;
                    }
                }
            }
            if (n > kMaxHostPcpus)
                n = kMaxHostPcpus;

            g_boot_apic_ids[0] = topo.bsp_id;
            for (uint32_t i = 1u; i < n && (i - 1u) < HOST_AP_LIMIT; ++i)
                g_boot_apic_ids[i] = topo.ap_ids[i - 1u];

            if (n <= 1u) {
                const apic bsp_apic = bind_apic(topo.lapic_base, topo.x2apic);
                if (!apic_init_local(bsp_apic)) {
                    err_out = "HOST BSP APIC INIT FAILED";
                    return false;
                }
                register_cores(1u, g_boot_apic_ids, nullptr, bsp_apic, 1u);
                return true;
            }

            uint32_t ap_count = n - 1u;
            if (ap_count > HOST_AP_LIMIT)
                ap_count = HOST_AP_LIMIT;
            if (!prepare_workers(boot, topo, wake_mode::poll, ap_count, g_boot_ap_handles, dispatch_bsp_handler)) {
                err_out = "HOST PARALLEL AP PREPARE FAILED";
                return false;
            }
            const apic bsp_apic = bind_apic(topo.lapic_base, topo.x2apic);
            if (!apic_init_local(bsp_apic)) {
                err_out = "HOST PARALLEL BSP APIC INIT FAILED";
                return false;
            }
            register_cores(1u, g_boot_apic_ids, g_boot_ap_handles, bsp_apic, n);
            for (uint32_t i = 0u; i < ap_count; ++i) {
                if (start_ap(g_boot_ap_handles[i], bsp_apic) != ap_start_result::started) {
                    err_out = "HOST PARALLEL AP START FAILED";
                    return false;
                }
                register_cores(i + 2u, g_boot_apic_ids, g_boot_ap_handles, bsp_apic, n);
            }
            return true;
        }
    }  // namespace

}  // namespace krnl::cpu

extern "C" bool firmware_managed_host_start(const struct syle_boot_info *boot) {
    if (!boot || boot->memory_map_bytes == 0u) {
        krnl::cpu::g_host_start_err = "HOST PARALLEL BOOT INFO INVALID";
        return false;
    }
    (void)krnl::acpi::init(*boot);
    if (!syle_runtime_profile_admitted(&boot->runtime)) {
        krnl::cpu::g_host_start_err = "INVALID RUNTIME PROFILE";
        return false;
    }
    if (boot->runtime.hosts == 1u)
        return true;
    if (!krnl::acpi::ready()) {
        krnl::cpu::g_host_start_err = "HOST PARALLEL ACPI RSDP MISSING";
        return false;
    }
    krnl::cpu::topology topo{};
    if (krnl::cpu::discover_topology(*boot, topo) != krnl::cpu::topology_result::ok || topo.enabled_count == 0u) {
        krnl::cpu::g_host_start_err = "HOST PARALLEL ACPI TOPOLOGY INVALID";
        return false;
    }
    return krnl::cpu::start_host_smp(*boot, topo, krnl::cpu::g_host_start_err);
}

extern "C" const char *firmware_managed_host_error(void) {
    return krnl::cpu::g_host_start_err;
}
