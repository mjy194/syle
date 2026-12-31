#include "internal.hpp"
#include "../acpi/acpi.hpp"
#include "../../include/syle/boot.h"
#include "../../include/syle/runtime_profile.h"

#include <cstddef>
#include <new>

extern "C" void smp_ipi_entry(void);

namespace krnl::cpu {

    namespace {
        constexpr uint32_t kMaxHostPcpus = HOST_AP_LIMIT + 1u;
        constexpr uint32_t kMaxPoolHosts = 4u;

        constinit uint32_t g_boot_apic_ids[kMaxHostPcpus]{};
        alignas(ap_ref) constinit std::byte g_boot_ap_handles_storage[sizeof(ap_ref) * HOST_AP_LIMIT]{};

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
            ap_ref *const boot_ap_handles = ::new (g_boot_ap_handles_storage) ap_ref[HOST_AP_LIMIT]{};
            if (!prepare_workers(boot, topo, wake_mode::poll, ap_count, boot_ap_handles, dispatch_bsp_handler)) {
                err_out = "HOST PARALLEL AP PREPARE FAILED";
                return false;
            }
            const apic bsp_apic = bind_apic(topo.lapic_base, topo.x2apic);
            if (!apic_init_local(bsp_apic)) {
                err_out = "HOST PARALLEL BSP APIC INIT FAILED";
                return false;
            }
            register_cores(1u, g_boot_apic_ids, boot_ap_handles, bsp_apic, n);
            (void)irq::reg(0x40u, smp_ipi_entry);
            for (uint32_t i = 0u; i < ap_count; ++i) {
                if (start_ap(boot_ap_handles[i], bsp_apic) != ap_start_result::started) {
                    err_out = "HOST PARALLEL AP START FAILED";
                    return false;
                }
                register_cores(i + 2u, g_boot_apic_ids, boot_ap_handles, bsp_apic, n);
            }
            return true;
        }
    }  // namespace

}  // namespace krnl::cpu

extern "C" bool krnl_cpu_start_smp(const struct syle_boot_info *boot, const char **err_out) noexcept {
    const char *err = "HOST PARALLEL START FAILED";
    if (!boot || boot->memory_map_bytes == 0u) {
        err = "HOST PARALLEL BOOT INFO INVALID";
        if (err_out)
            *err_out = err;
        return false;
    }
    (void)krnl::acpi::init(*boot);
    if (!syle_runtime_profile_admitted(&boot->runtime)) {
        err = "INVALID RUNTIME PROFILE";
        if (err_out)
            *err_out = err;
        return false;
    }
    if (boot->runtime.hosts == 1u)
        return true;
    if (!krnl::acpi::ready()) {
        err = "HOST PARALLEL ACPI RSDP MISSING";
        if (err_out)
            *err_out = err;
        return false;
    }
    krnl::cpu::topology topo{};
    if (krnl::cpu::discover_topology(*boot, topo) != krnl::cpu::topology_result::ok || topo.enabled_count == 0u) {
        err = "HOST PARALLEL ACPI TOPOLOGY INVALID";
        if (err_out)
            *err_out = err;
        return false;
    }
    const bool ok = krnl::cpu::start_host_smp(*boot, topo, err);
    if (!ok && err_out)
        *err_out = err;
    return ok;
}
