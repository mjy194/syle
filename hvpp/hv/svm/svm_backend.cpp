#include "svm_backend.hpp"
#include "../backend/cpu_probe.hpp"

namespace syle::svm {

    namespace {

        constexpr uint32_t kMsrStar = 0xc0000081u;
        constexpr uint32_t kMsrLstar = 0xc0000082u;
        constexpr uint32_t kMsrCstar = 0xc0000083u;
        constexpr uint32_t kMsrSfmask = 0xc0000084u;
        constexpr uint32_t kMsrPat = 0x00000277u;
        constexpr uint32_t kMsrApicBase = 0x0000001bu;

        bool svm_probe_supported() noexcept {
            return detect_host_vendor() == hv_vendor::amd_svm;
        }

        void probe_svm_cpuid_caps(hv_caps &caps) noexcept {
            caps.phys_addr_bits = detect_phys_addr_bits();
#if defined(__x86_64__) || defined(__i386__)
            uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
            if (eax >= 0x8000000au) {
                __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x8000000au), "c"(0u));
                caps.has_ept_npt = (edx & (1u << 0)) != 0;
                caps.has_vpid_asid = (ebx > 1u);
                caps.has_apicv_avic = (edx & (1u << 13)) != 0;
            }
#endif
        }

    }  // namespace

    hv_status backend::probe(hv_caps &caps) noexcept {
        caps = {};
        if (!svm_probe_supported())
            return hv_status::unsupported;
        caps.vendor = hv_vendor::amd_svm;
        probe_svm_cpuid_caps(caps);
        return hv_status::ok;
    }

    /* Ring-0 EFER.SVME/VM_HSAVE_PA, hardware NPT root/map/INVLPGA, and VMRUN
     * are not yet wired to this unified entry; return unsupported honestly instead of
     * fabricating success or synthetic exits. */
    hv_status backend::enable_pcpu(uint32_t) noexcept {
        return hv_status::unsupported;
    }

    hv_status backend::disable_pcpu(uint32_t) noexcept {
        return hv_status::unsupported;
    }

    hv_status backend::mmu_init(const host_ops &, const hv_caps &, uint16_t, uint64_t &root_pa,
                                uint64_t &root_token) noexcept {
        root_pa = 0;
        root_token = 0;
        return hv_status::unsupported;
    }

    hv_status backend::mmu_destroy(uint64_t) noexcept {
        return hv_status::unsupported;
    }

    hv_status backend::mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) ||
            gpa + size < gpa || hpa + size < hpa)
            return hv_status::invalid_arg;
        return hv_status::unsupported;
    }

    hv_status backend::mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        return hv_status::unsupported;
    }

    hv_status backend::mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        return hv_status::unsupported;
    }

    hv_status backend::mmu_flush(uint16_t, uint64_t root_token) noexcept {
        return root_token != 0 ? hv_status::unsupported : hv_status::invalid_arg;
    }

    hv_status backend::cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept {
        if (root_token == 0 || (root_token & 0xfffu) != 0)
            return hv_status::invalid_arg;
        cpu = {};
        cpu.vcpu_id = vcpu_id;
        cpu.pcpu_id = -1;
        cpu.ncr3 = root_token;
        cpu.msr_pat = 0x0007040600070406ull;
        return hv_status::ok;
    }

    hv_status backend::cpu_destroy(cpu_state &cpu) noexcept {
        cpu = {};
        cpu.pcpu_id = -1;
        return hv_status::ok;
    }

    hv_status backend::cpu_bind(cpu_state &cpu, uint32_t) noexcept {
        if (cpu.ncr3 == 0)
            return hv_status::invalid_state;
        return hv_status::unsupported;
    }

    hv_status backend::cpu_unbind(cpu_state &cpu) noexcept {
        if (cpu.pcpu_id < 0)
            return hv_status::invalid_state;
        return hv_status::unsupported;
    }

    hv_status backend::cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept {
        out = cpu.gprs;
        return hv_status::ok;
    }

    hv_status backend::cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept {
        cpu.gprs = in;
        return hv_status::ok;
    }

    hv_status backend::cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept {
        out = cpu.sregs;
        return hv_status::ok;
    }

    hv_status backend::cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept {
        cpu.sregs = in;
        return hv_status::ok;
    }

    hv_status backend::cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept {
        switch (msr) {
            case kMsrStar: val = cpu.msr_star; return hv_status::ok;
            case kMsrLstar: val = cpu.msr_lstar; return hv_status::ok;
            case kMsrCstar: val = cpu.msr_cstar; return hv_status::ok;
            case kMsrSfmask: val = cpu.msr_sfmask; return hv_status::ok;
            case kMsrPat: val = cpu.msr_pat; return hv_status::ok;
            case kMsrApicBase: val = cpu.msr_apic_base; return hv_status::ok;
            default: return hv_status::unsupported;
        }
    }

    hv_status backend::cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept {
        switch (msr) {
            case kMsrStar: cpu.msr_star = val; return hv_status::ok;
            case kMsrLstar: cpu.msr_lstar = val; return hv_status::ok;
            case kMsrCstar: cpu.msr_cstar = val; return hv_status::ok;
            case kMsrSfmask: cpu.msr_sfmask = val; return hv_status::ok;
            case kMsrPat: cpu.msr_pat = val; return hv_status::ok;
            case kMsrApicBase: cpu.msr_apic_base = val; return hv_status::ok;
            default: return hv_status::unsupported;
        }
    }

    hv_status backend::cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept {
        cpu.controls = ctrl;
        return hv_status::ok;
    }

    hv_status backend::cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept {
        cpu.pending_event = ev;
        cpu.has_pending_event = true;
        return hv_status::ok;
    }

    hv_status backend::cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept {
        cpu.irq_window = enable;
        return hv_status::ok;
    }

    hv_status backend::cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept {
        out_exit = {};
        if (cpu.pcpu_id < 0 || cpu.ncr3 == 0)
            return hv_status::not_bound;
        return hv_status::unsupported;
    }

}  // namespace syle::svm
