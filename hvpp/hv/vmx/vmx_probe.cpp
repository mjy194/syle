#include "vmx_probe.hpp"

#ifndef SYLE_VMX_PROBE_POLICY_ONLY
#include "../hv.hpp"
#ifdef VMX_ROOT_TEST
#include "mtrr_memory.hpp"
#endif

extern "C" {
#include "../../../include/syle/host_log.h"
#ifdef VMX_ROOT_TEST
#include "../../../include/syle/host_memory.h"
#ifdef VMX_NESTED_VCPU_TEST
#include "../../../hv/nested_vcpu.h"
#if !defined(VMX_GUEST_TEST) || !defined(VMX_EPT_TEST) || !defined(VMX_NESTED_TEST)
#error "nested vCPU context diagnostic requires root, guest, EPT and nested execution"
#endif
#endif
#ifdef VMX_EPT_TEST
#include "../../../hv/ept.h"
#endif
#ifdef VMX_GUEST_TEST
#include "../../../hv/vmx_guest.h"
#endif
#endif
}
#endif

namespace syle::vmx {

    const char *check_caps(const caps &c) noexcept {
        if (!(c.feature_control & 1u))
            return "FEATURE_CONTROL_UNLOCKED";
        if (!(c.feature_control & 4u))
            return "FIRMWARE_DISABLED";
        const unsigned size = static_cast<unsigned>((c.basic >> 32) & 0x1fffu);
        if (!size || size > 4096u || (c.basic & (uint64_t{1} << 31)))
            return "INVALID_BASIC";
        if (((c.basic >> 50) & 15u) != 6u)
            return "UNSUPPORTED_MEMORY_TYPE";
        if (c.cr4 & (uint64_t{1} << 13))
            return "ALREADY_VMXE";
        if ((c.cr0 & c.cr0_fixed0) != c.cr0_fixed0 || (c.cr0 & ~c.cr0_fixed1))
            return "CR0_FIXED_BITS";
        const uint64_t proposed = c.cr4 | (uint64_t{1} << 13);
        if ((proposed & c.cr4_fixed0) != c.cr4_fixed0 || (proposed & ~c.cr4_fixed1))
            return "CR4_FIXED_BITS";
        return nullptr;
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
        uint32_t a = 1u, b = 0, c = 0, d = 0;
        __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
        if (!(c & (1u << 5))) {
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
        const uint64_t limit = (hw.basic & (uint64_t{1} << 48)) ? (uint64_t{1} << 32) : pmm_address_limit();
        const uint64_t physical = pmm_alloc_page_below(limit);
        if (!physical) {
            log_text("VMX.NO_REGION\n");
            return;
        }
        if (!mtrr_snapshot::is_current_wb_page(physical)) {
            log_text("VMX.BLOCKED REGION_EFFECTIVE_TYPE_NOT_WB\n");
            if (!pmm_free_page(physical))
                panic("VMX REGION FREE FAILED");
            return;
        }
        auto *region = static_cast<volatile uint32_t *>(paging_phys_to_virt(physical));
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
#ifdef VMX_GUEST_TEST
#ifdef VMX_NESTED_VCPU_TEST
            nested_vcpu vcpu{};
#endif
            const uint64_t vmcs = pmm_alloc_page_below(limit);
            if (!vmcs)
                log_text("VMX.GUEST_BLOCKED NO_VMCS_REGION\n");
            else if (!mtrr_snapshot::is_current_wb_page(vmcs))
                log_text("VMX.GUEST_BLOCKED VMCS_EFFECTIVE_TYPE_NOT_WB\n");
#ifdef VMX_NESTED_VCPU_TEST
            else
                (void)vmx_guest_run_context(&vcpu, vmcs, hw.basic);
#else
            else
                (void)vmx_guest_run(vmcs, hw.basic);
#endif
            /* guest_run must leave no current VMCS; VMXOFF before freeing any region. */
#endif
            __asm__ volatile("vmxoff; setc %0; setz %1" : "=qm"(cf), "=qm"(zf) : : "cc", "memory");
            if (cf || zf)
                panic("VMXOFF FAILED; REGION RETAINED");
#ifdef VMX_EPT_TEST
#ifdef VMX_NESTED_VCPU_TEST
            if (vcpu.busy || (vcpu.vmcs01 && !vcpu.cleared01) || (vcpu.vmcs02 && !vcpu.cleared02))
                panic("NESTED CTX STILL OWNED RETAIN");
            ept_fixture_destroy(&vcpu.fixture);
#else
            ept_guest_release();
#endif
#endif
#ifdef VMX_GUEST_TEST
            if (vmcs && !pmm_free_page(vmcs))
                panic("VMCS REGION FREE FAILED");
            log_text("VMX.ROOT_ROUNDTRIP_PASS (guest result logged separately)\n");
#else
            log_text("VMX.ROOT_ROUNDTRIP_PASS (no guest launched)\n");
#endif
        }
        __asm__ volatile("mov %0,%%cr4" : : "r"(hw.cr4) : "memory");
        if (!pmm_free_page(physical))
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
#endif
