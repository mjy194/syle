#include "vmx_probe.hpp"
#include <syle/vmx_gate.h>

#ifndef SYLE_VMX_PROBE_POLICY_ONLY
#include <hv/hv.hpp>
#ifdef VMX_ROOT_TEST
#include "mtrr_memory.hpp"
#endif

extern "C" {
#include <syle/host_log.h>
#ifdef VMX_ROOT_TEST
bool syle_vmx_probe_alloc_page(bool below_4g, uint64_t *pa_out, void **va_out);
bool syle_vmx_probe_free_page(uint64_t pa);
#endif
}
#endif

namespace syle::vmx {

    const char *check_caps(const caps &c) noexcept {
        syle_vmx_caps shared{};
        shared.feature = c.feature_control;
        shared.basic = c.basic;
        shared.cr0 = c.cr0;
        shared.cr4 = c.cr4;
        shared.cr0_fixed0 = c.cr0_fixed0;
        shared.cr0_fixed1 = c.cr0_fixed1;
        shared.cr4_fixed0 = c.cr4_fixed0;
        shared.cr4_fixed1 = c.cr4_fixed1;
        shared.intel_vmx = 1u;
        shared.flags = SYLE_VMX_GATE_ALLOW_NESTED;
        switch (syle_vmx_gate_caps(&shared)) {
            case SYLE_OK:
                return nullptr;
            case SYLE_FEATURE_UNLOCKED:
                return "FEATURE_CONTROL_UNLOCKED";
            case SYLE_FIRMWARE_DISABLED:
                return "FIRMWARE_DISABLED";
            case SYLE_BAD_BASIC:
                return (((c.basic >> 50) & 15u) != 6u) ? "UNSUPPORTED_MEMORY_TYPE" : "INVALID_BASIC";
            case SYLE_ALREADY_OWNED:
                return "ALREADY_VMXE";
            case SYLE_CR0_INVALID:
                return "CR0_FIXED_BITS";
            case SYLE_CR4_INVALID:
                return "CR4_FIXED_BITS";
            default:
                return "INVALID_BASIC";
        }
    }

#ifndef SYLE_VMX_PROBE_POLICY_ONLY
    namespace {

        [[nodiscard]] uint64_t read_msr(uint32_t msr) noexcept {
            uint32_t lo = 0;
            uint32_t hi = 0;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }

    }  // namespace

    void probe() noexcept {
        hv_caps probed{};
        if (probe_caps(probed) != hv_status::ok) {
            log_text("VMX.UNAVAILABLE CPUID.VMX=0; no VMX MSRs/instructions executed\n");
            return;
        }
        caps hw{};
        hw.feature_control = read_msr(0x3a);
        hw.basic = read_msr(0x480);
        hw.cr0_fixed0 = read_msr(0x486);
        hw.cr0_fixed1 = read_msr(0x487);
        hw.cr4_fixed0 = read_msr(0x488);
        hw.cr4_fixed1 = read_msr(0x489);
        __asm__ volatile("mov %%cr0,%0" : "=r"(hw.cr0));
        __asm__ volatile("mov %%cr4,%0" : "=r"(hw.cr4));
        log_text("VMX.FEATURE_CONTROL=");
        log_hex(hw.feature_control);
        log_text("VMX.BASIC=");
        log_hex(hw.basic);
        if (const char *reason = check_caps(hw)) {
            log_text("VMX.BLOCKED ");
            log_text(reason);
            log_text("\n");
            return;
        }
        log_text("VMX.CAPABILITY_GATE_PASS (not VMX execution)\n");
#ifndef VMX_ROOT_TEST
        log_text("VMX.ROOT_TEST_DISABLED\n");
#else
        /* Explicit diagnostic build only. Never write IA32_FEATURE_CONTROL.
         * Allocator admits WB RAM only. Region uses required revision and alignment.
         * CPU may restrict VMX control structures to low 4 GiB via BASIC[48]. */
        const bool below_4g = syle_vmx_requires_32bit_phys(hw.basic) != 0;
        uint64_t physical = 0;
        void *region_va = nullptr;
        if (!syle_vmx_probe_alloc_page(below_4g, &physical, &region_va)) {
            log_text("VMX.NO_REGION\n");
            return;
        }
        if (!mtrr_snapshot::is_current_wb_page(physical)) {
            log_text("VMX.BLOCKED REGION_EFFECTIVE_TYPE_NOT_WB\n");
            if (!syle_vmx_probe_free_page(physical))
                panic("VMX REGION FREE FAILED");
            return;
        }
        auto *region = static_cast<volatile uint32_t *>(region_va);
        for (unsigned i = 0; i < 1024u; ++i)
            region[i] = 0u;
        region[0] = static_cast<uint32_t>(hw.basic) & 0x7fffffffu;
        const uint64_t enabled = hw.cr4 | (uint64_t{1} << 13);
        __asm__ volatile("mov %0,%%cr4" : : "r"(enabled) : "memory");
        unsigned char cf = 0;
        unsigned char zf = 0;
        __asm__ volatile("vmxon %2; setc %0; setz %1" : "=qm"(cf), "=qm"(zf) : "m"(physical) : "cc", "memory");
        if (cf || zf) {
            log_text(cf ? "VMX.VMXON_FAIL_INVALID\n" : "VMX.VMXON_FAIL_VALID\n");
        } else {
            log_text("VMX.ROOT_ENTERED\n");
            __asm__ volatile("vmxoff; setc %0; setz %1" : "=qm"(cf), "=qm"(zf) : : "cc", "memory");
            if (cf || zf)
                panic("VMXOFF FAILED; REGION RETAINED");
            log_text("VMX.ROOT_ROUNDTRIP_PASS (no guest launched)\n");
        }
        __asm__ volatile("mov %0,%%cr4" : : "r"(hw.cr4) : "memory");
        if (!syle_vmx_probe_free_page(physical))
            panic("VMX REGION FREE FAILED");
#endif
    }
#endif

}  // namespace syle::vmx

#ifndef SYLE_VMX_PROBE_POLICY_ONLY
namespace syle {
    void hv::probe_platform() noexcept {
        vmx::probe();
    }
}  // namespace syle

extern "C" void syle_platform_probe(void) {
    syle::hv::probe_platform();
}
#endif
