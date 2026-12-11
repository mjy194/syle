#include "svm_backend.hpp"

namespace syle {

    namespace {

        bool svm_probe_supported() noexcept {
            return detect_host_vendor() == hv_vendor::amd_svm;
        }

        void probe_svm_cpuid_caps(hv_caps &caps) noexcept {
#if defined(__x86_64__) || defined(__i386__)
            uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
            const uint32_t max_ext = eax;
            if (max_ext >= 0x80000008u) {
                __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
                const uint8_t bits = static_cast<uint8_t>(eax & 0xffu);
                if (bits >= 36u && bits <= 52u)
                    caps.phys_addr_bits = bits;
            }
            if (max_ext >= 0x8000000au) {
                __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x8000000au), "c"(0u));
                caps.has_ept_npt = (edx & (1u << 0)) != 0;
                caps.has_vpid_asid = (ebx > 1u);
                caps.has_apicv_avic = (edx & (1u << 13)) != 0;
            }
#else
            (void)caps;
#endif
        }

        bool svm_encode_field(syle_hw_field field, uint32_t &out_native_id) noexcept {
            switch (field) {
                case SYLE_HW_GUEST_RIP: out_native_id = SYLE_VMCB_RIP; return true;
                case SYLE_HW_GUEST_RSP: out_native_id = SYLE_VMCB_RSP; return true;
                case SYLE_HW_GUEST_RFLAGS: out_native_id = SYLE_VMCB_RFLAGS; return true;
                case SYLE_HW_GUEST_CR0: out_native_id = SYLE_VMCB_CR0; return true;
                case SYLE_HW_GUEST_CR3: out_native_id = SYLE_VMCB_CR3; return true;
                case SYLE_HW_GUEST_CR4: out_native_id = SYLE_VMCB_CR4; return true;
                case SYLE_HW_GUEST_EFER: out_native_id = SYLE_VMCB_EFER; return true;
                case SYLE_HW_GUEST_CS_SELECTOR: out_native_id = SYLE_VMCB_CS_SELECTOR; return true;
                case SYLE_HW_GUEST_CS_AR: out_native_id = SYLE_VMCB_CS_ATTRIB; return true;
                case SYLE_HW_GUEST_CS_BASE: out_native_id = SYLE_VMCB_CS_BASE; return true;
                case SYLE_HW_GUEST_DR7: out_native_id = SYLE_VMCB_DR7; return true;
                case SYLE_HW_GUEST_PAT: out_native_id = SYLE_VMCB_G_PAT; return true;
                case SYLE_HW_GUEST_INTERRUPTIBILITY: out_native_id = SYLE_VMCB_INTERRUPT_SHADOW; return true;
                case SYLE_HW_ENTRY_INTR_INFO: out_native_id = SYLE_VMCB_EVENTINJ; return true;
                case SYLE_HW_EXIT_REASON: out_native_id = SYLE_VMCB_EXITCODE; return true;
                case SYLE_HW_EXIT_QUALIFICATION: out_native_id = SYLE_VMCB_EXITINFO1; return true;
                case SYLE_HW_IDT_VECTORING_INFO: out_native_id = SYLE_VMCB_EXITINTINFO; return true;
                default: return false;
            }
        }

        syle_hw_field svm_decode_field(uint32_t native_id) noexcept {
            switch (native_id) {
                case SYLE_VMCB_RIP: return SYLE_HW_GUEST_RIP;
                case SYLE_VMCB_RSP: return SYLE_HW_GUEST_RSP;
                case SYLE_VMCB_RFLAGS: return SYLE_HW_GUEST_RFLAGS;
                case SYLE_VMCB_CR0: return SYLE_HW_GUEST_CR0;
                case SYLE_VMCB_CR3: return SYLE_HW_GUEST_CR3;
                case SYLE_VMCB_CR4: return SYLE_HW_GUEST_CR4;
                case SYLE_VMCB_EFER: return SYLE_HW_GUEST_EFER;
                case SYLE_VMCB_CS_SELECTOR: return SYLE_HW_GUEST_CS_SELECTOR;
                case SYLE_VMCB_CS_ATTRIB: return SYLE_HW_GUEST_CS_AR;
                case SYLE_VMCB_CS_BASE: return SYLE_HW_GUEST_CS_BASE;
                case SYLE_VMCB_DR7: return SYLE_HW_GUEST_DR7;
                case SYLE_VMCB_G_PAT: return SYLE_HW_GUEST_PAT;
                case SYLE_VMCB_INTERRUPT_SHADOW: return SYLE_HW_GUEST_INTERRUPTIBILITY;
                case SYLE_VMCB_EVENTINJ: return SYLE_HW_ENTRY_INTR_INFO;
                case SYLE_VMCB_EXITCODE: return SYLE_HW_EXIT_REASON;
                case SYLE_VMCB_EXITINFO1: return SYLE_HW_EXIT_QUALIFICATION;
                case SYLE_VMCB_EXITINTINFO: return SYLE_HW_IDT_VECTORING_INFO;
                default: return SYLE_HW_FIELD_INVALID;
            }
        }

        syle_hv_exit_kind svm_classify_exit(uint64_t raw_reason) noexcept {
            if (raw_reason <= SYLE_SVM_EXIT_CR15_WRITE)
                return SYLE_HV_EXIT_CR_ACCESS;
            if (raw_reason >= SYLE_SVM_EXIT_DR0_READ && raw_reason <= SYLE_SVM_EXIT_DR15_WRITE)
                return SYLE_HV_EXIT_DR_ACCESS;
            if (raw_reason >= SYLE_SVM_EXIT_EXCP_FIRST && raw_reason <= SYLE_SVM_EXIT_EXCP_LAST)
                return SYLE_HV_EXIT_EXCEPTION_NMI;
            switch (raw_reason) {
                case SYLE_SVM_EXIT_INTR: return SYLE_HV_EXIT_EXTERNAL_IRQ;
                case SYLE_SVM_EXIT_NMI: return SYLE_HV_EXIT_EXCEPTION_NMI;
                case SYLE_SVM_EXIT_VINTR: return SYLE_HV_EXIT_IRQ_WINDOW;
                case SYLE_SVM_EXIT_RDTSC: return SYLE_HV_EXIT_RDTSC;
                case SYLE_SVM_EXIT_RDPMC: return SYLE_HV_EXIT_RDPMC;
                case SYLE_SVM_EXIT_CPUID: return SYLE_HV_EXIT_CPUID;
                case SYLE_SVM_EXIT_PAUSE: return SYLE_HV_EXIT_PAUSE;
                case SYLE_SVM_EXIT_HLT: return SYLE_HV_EXIT_HLT;
                case SYLE_SVM_EXIT_INVLPG: return SYLE_HV_EXIT_INVLPG;
                case SYLE_SVM_EXIT_IOIO: return SYLE_HV_EXIT_IO;
                case SYLE_SVM_EXIT_MSR: return SYLE_HV_EXIT_RDMSR;
                case SYLE_SVM_EXIT_SHUTDOWN: return SYLE_HV_EXIT_TRIPLE_FAULT;
                case SYLE_SVM_EXIT_VMMCALL: return SYLE_HV_EXIT_HYPERCALL;
                case SYLE_SVM_EXIT_VMRUN:
                case SYLE_SVM_EXIT_VMLOAD:
                case SYLE_SVM_EXIT_VMSAVE:
                case SYLE_SVM_EXIT_STGI:
                case SYLE_SVM_EXIT_CLGI:
                case SYLE_SVM_EXIT_SKINIT:
                case SYLE_SVM_EXIT_INVLPGA:
                    return SYLE_HV_EXIT_VIRT_INSN;
                case SYLE_SVM_EXIT_WBINVD: return SYLE_HV_EXIT_WBINVD;
                case SYLE_SVM_EXIT_XSETBV: return SYLE_HV_EXIT_XSETBV;
                case SYLE_SVM_EXIT_NPF: return SYLE_HV_EXIT_STAGE2_FAULT;
                default: return SYLE_HV_EXIT_UNKNOWN;
            }
        }

        bool svm_is_virt_msr(uint32_t msr) noexcept {
            return msr == SYLE_SVM_MSR_VM_CR || msr == SYLE_SVM_MSR_VM_HSAVE_PA;
        }

        constinit const abi::hv_backend_ops g_svm_backend{
            hv_vendor::amd_svm,
            "amd-svm",
            svm_probe_supported,
            svm_encode_field,
            svm_decode_field,
            svm_classify_exit,
            svm_is_virt_msr,
            nullptr,
            true,
        };

    }  // namespace

    const abi::hv_backend_ops &svm_backend_ops() noexcept {
        return g_svm_backend;
    }

    namespace svm {

        namespace {
            constexpr uint32_t kMsrStar = 0xc0000081u;
            constexpr uint32_t kMsrLstar = 0xc0000082u;
            constexpr uint32_t kMsrCstar = 0xc0000083u;
            constexpr uint32_t kMsrSfmask = 0xc0000084u;
            constexpr uint32_t kMsrPat = 0x00000277u;
            constexpr uint32_t kMsrApicBase = 0x0000001bu;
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

    }  // namespace svm

}  // namespace syle
