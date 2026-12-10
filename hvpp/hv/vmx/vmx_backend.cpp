#include "vmx_backend.hpp"

namespace syle {

    namespace {

        bool vmx_probe_supported() noexcept {
            return detect_host_vendor() == hv_vendor::intel_vmx;
        }

        uint8_t probe_phys_addr_bits() noexcept {
#if defined(__x86_64__) || defined(__i386__)
            uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
            if (eax >= 0x80000008u) {
                __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
                const uint8_t bits = static_cast<uint8_t>(eax & 0xffu);
                if (bits >= 36u && bits <= 52u)
                    return bits;
            }
#endif
            return 48u;
        }

        bool vmx_encode_field(syle_hw_field field, uint32_t &out_native_id) noexcept {
            switch (field) {
                case SYLE_HW_GUEST_RIP: out_native_id = 0x681eu; return true;
                case SYLE_HW_GUEST_RSP: out_native_id = 0x681cu; return true;
                case SYLE_HW_GUEST_RFLAGS: out_native_id = 0x6820u; return true;
                case SYLE_HW_GUEST_CR0: out_native_id = 0x6800u; return true;
                case SYLE_HW_GUEST_CR3: out_native_id = 0x6802u; return true;
                case SYLE_HW_GUEST_CR4: out_native_id = 0x6804u; return true;
                case SYLE_HW_GUEST_EFER: out_native_id = 0x2806u; return true;
                case SYLE_HW_GUEST_CS_SELECTOR: out_native_id = 0x0802u; return true;
                case SYLE_HW_GUEST_CS_AR: out_native_id = 0x4816u; return true;
                case SYLE_HW_GUEST_CS_BASE: out_native_id = 0x6808u; return true;
                case SYLE_HW_GUEST_DR7: out_native_id = 0x681au; return true;
                case SYLE_HW_GUEST_PAT: out_native_id = 0x2804u; return true;
                case SYLE_HW_GUEST_INTERRUPTIBILITY: out_native_id = 0x4824u; return true;
                case SYLE_HW_GUEST_ACTIVITY_STATE: out_native_id = 0x4826u; return true;
                case SYLE_HW_GUEST_PENDING_DEBUG: out_native_id = 0x6822u; return true;
                case SYLE_HW_ENTRY_INTR_INFO: out_native_id = 0x4016u; return true;
                case SYLE_HW_EXIT_REASON: out_native_id = 0x4402u; return true;
                case SYLE_HW_EXIT_QUALIFICATION: out_native_id = 0x6400u; return true;
                case SYLE_HW_EXIT_INSN_LEN: out_native_id = 0x440cu; return true;
                case SYLE_HW_EXIT_INTR_INFO: out_native_id = 0x4404u; return true;
                case SYLE_HW_IDT_VECTORING_INFO: out_native_id = 0x4408u; return true;
                case SYLE_HW_PIN_CONTROLS: out_native_id = 0x4000u; return true;
                case SYLE_HW_PRIMARY_CONTROLS: out_native_id = 0x4002u; return true;
                case SYLE_HW_SECONDARY_CONTROLS: out_native_id = 0x401eu; return true;
                case SYLE_HW_PREEMPTION_TIMER: out_native_id = 0x482eu; return true;
                case SYLE_HW_CR0_MASK: out_native_id = 0x6000u; return true;
                case SYLE_HW_CR0_SHADOW: out_native_id = 0x6004u; return true;
                case SYLE_HW_CR4_MASK: out_native_id = 0x6002u; return true;
                case SYLE_HW_CR4_SHADOW: out_native_id = 0x6006u; return true;
                default: return false;
            }
        }

        syle_hw_field vmx_decode_field(uint32_t native_id) noexcept {
            switch (native_id) {
                case 0x681eu: return SYLE_HW_GUEST_RIP;
                case 0x681cu: return SYLE_HW_GUEST_RSP;
                case 0x6820u: return SYLE_HW_GUEST_RFLAGS;
                case 0x6800u: return SYLE_HW_GUEST_CR0;
                case 0x6802u: return SYLE_HW_GUEST_CR3;
                case 0x6804u: return SYLE_HW_GUEST_CR4;
                case 0x2806u: return SYLE_HW_GUEST_EFER;
                case 0x0802u: return SYLE_HW_GUEST_CS_SELECTOR;
                case 0x4816u: return SYLE_HW_GUEST_CS_AR;
                case 0x6808u: return SYLE_HW_GUEST_CS_BASE;
                case 0x681au: return SYLE_HW_GUEST_DR7;
                case 0x2804u: return SYLE_HW_GUEST_PAT;
                case 0x4824u: return SYLE_HW_GUEST_INTERRUPTIBILITY;
                case 0x4826u: return SYLE_HW_GUEST_ACTIVITY_STATE;
                case 0x6822u: return SYLE_HW_GUEST_PENDING_DEBUG;
                case 0x4016u: return SYLE_HW_ENTRY_INTR_INFO;
                case 0x4402u: return SYLE_HW_EXIT_REASON;
                case 0x6400u: return SYLE_HW_EXIT_QUALIFICATION;
                case 0x440cu: return SYLE_HW_EXIT_INSN_LEN;
                case 0x4404u: return SYLE_HW_EXIT_INTR_INFO;
                case 0x4408u: return SYLE_HW_IDT_VECTORING_INFO;
                case 0x4000u: return SYLE_HW_PIN_CONTROLS;
                case 0x4002u: return SYLE_HW_PRIMARY_CONTROLS;
                case 0x401eu: return SYLE_HW_SECONDARY_CONTROLS;
                case 0x482eu: return SYLE_HW_PREEMPTION_TIMER;
                case 0x6000u: return SYLE_HW_CR0_MASK;
                case 0x6004u: return SYLE_HW_CR0_SHADOW;
                case 0x6002u: return SYLE_HW_CR4_MASK;
                case 0x6006u: return SYLE_HW_CR4_SHADOW;
                default: return SYLE_HW_FIELD_INVALID;
            }
        }

        syle_hv_exit_kind vmx_classify_exit(uint64_t raw_reason) noexcept {
            const uint32_t basic = static_cast<uint32_t>(raw_reason & 0xffffu);
            switch (basic) {
                case 0u: return SYLE_HV_EXIT_EXCEPTION_NMI;
                case 1u: return SYLE_HV_EXIT_EXTERNAL_IRQ;
                case 2u: return SYLE_HV_EXIT_TRIPLE_FAULT;
                case 7u: return SYLE_HV_EXIT_IRQ_WINDOW;
                case 10u: return SYLE_HV_EXIT_CPUID;
                case 12u: return SYLE_HV_EXIT_HLT;
                case 14u: return SYLE_HV_EXIT_INVLPG;
                case 15u: return SYLE_HV_EXIT_RDPMC;
                case 16u: return SYLE_HV_EXIT_RDTSC;
                case 18u: return SYLE_HV_EXIT_HYPERCALL;
                case 19u:
                case 20u:
                case 21u:
                case 22u:
                case 23u:
                case 24u:
                case 25u:
                case 26u:
                case 27u:
                case 50u:
                case 53u:
                    return SYLE_HV_EXIT_VIRT_INSN;
                case 28u: return SYLE_HV_EXIT_CR_ACCESS;
                case 29u: return SYLE_HV_EXIT_DR_ACCESS;
                case 30u: return SYLE_HV_EXIT_IO;
                case 31u: return SYLE_HV_EXIT_RDMSR;
                case 32u: return SYLE_HV_EXIT_WRMSR;
                case 37u: return SYLE_HV_EXIT_MONITOR_TRAP;
                case 40u: return SYLE_HV_EXIT_PAUSE;
                case 43u: return SYLE_HV_EXIT_TPR_THRESHOLD;
                case 48u: return SYLE_HV_EXIT_STAGE2_FAULT;
                case 49u: return SYLE_HV_EXIT_STAGE2_MISCONFIG;
                case 52u: return SYLE_HV_EXIT_PREEMPTION_TIMER;
                case 54u: return SYLE_HV_EXIT_WBINVD;
                case 55u: return SYLE_HV_EXIT_XSETBV;
                default: return SYLE_HV_EXIT_UNKNOWN;
            }
        }

        bool vmx_is_virt_msr(uint32_t msr) noexcept {
            return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
        }

        hv::mmu_rc to_mmu_rc(hv_ept_result r) noexcept {
            switch (r) {
                case HV_EPT_OK: return hv::mmu_rc::ok;
                case HV_EPT_INVALID: return hv::mmu_rc::inval;
                case HV_EPT_CONFLICT: return hv::mmu_rc::conflict;
                case HV_EPT_ABSENT: return hv::mmu_rc::miss;
                case HV_EPT_RESOURCE: return hv::mmu_rc::oom;
                default: return hv::mmu_rc::fail;
            }
        }

        constinit const abi::hv_backend_ops g_vmx_backend{
            hv_vendor::intel_vmx,
            "intel-vmx",
            vmx_probe_supported,
            vmx_encode_field,
            vmx_decode_field,
            vmx_classify_exit,
            vmx_is_virt_msr,
            nullptr,
            true,
        };

        constinit const hv::mmu_ops g_ept_mmu_ops{
            [](void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
               bool large) noexcept {
                return to_mmu_rc(static_cast<vmx::ept *>(ctx)->map(gpa, hpa, sz, perm, mtype, large));
            },
            [](void *ctx, uint64_t gpa, uint64_t sz) noexcept {
                return to_mmu_rc(static_cast<vmx::ept *>(ctx)->unmap(gpa, sz));
            },
            [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
                return to_mmu_rc(static_cast<vmx::ept *>(ctx)->protect(gpa, sz, perm));
            },
            [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
                return to_mmu_rc(static_cast<vmx::ept *>(ctx)->retype(gpa, sz, mtype));
            },
            [](const void *ctx, uint64_t gpa, hv::mmu_map &out) noexcept {
                hv_ept_mapping m{};
                const auto r = static_cast<const vmx::ept *>(ctx)->translate(gpa, m);
                if (r == HV_EPT_OK)
                    out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                           static_cast<uint8_t>(m.memory_type)};
                return to_mmu_rc(r);
            },
            [](void *ctx) noexcept { return static_cast<vmx::ept *>(ctx)->can_edit(); },
            [](void *ctx) noexcept { return static_cast<vmx::ept *>(ctx)->synchronize(); },
            [](void *ctx) noexcept { return static_cast<vmx::ept *>(ctx)->publish(); },
            [](void *ctx) noexcept { return static_cast<vmx::ept *>(ctx)->close(); },
            [](const void *ctx) noexcept { return static_cast<const vmx::ept *>(ctx)->ready(); },
            [](const void *ctx) noexcept { return static_cast<const vmx::ept *>(ctx)->failed(); },
            [](const void *ctx) noexcept { return static_cast<const vmx::ept *>(ctx)->closed(); },
            [](const void *ctx) noexcept { return static_cast<const vmx::ept *>(ctx)->eptp() & ~UINT64_C(0xfff); },
        };

    }  // namespace

    const abi::hv_backend_ops &vmx_backend_ops() noexcept {
        return g_vmx_backend;
    }

    hv::mmu make_ept_mmu(vmx::ept &tables) noexcept {
        return hv::mmu(&tables, &g_ept_mmu_ops);
    }

    namespace vmx {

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
            if (!vmx_probe_supported())
                return hv_status::unsupported;
            caps.vendor = hv_vendor::intel_vmx;
            caps.phys_addr_bits = probe_phys_addr_bits();
            return hv_status::ok;
        }

        /* Ring-0 VMXON/VMXOFF, hardware EPT root/map/INVEPT, and VMCS VMPTRLD/VMLAUNCH
         * are not yet wired to this unified entry; return unsupported honestly instead of
         * fabricating success or synthetic exits. */
        hv_status backend::enable_pcpu(uint32_t) noexcept {
            return hv_status::unsupported;
        }

        hv_status backend::disable_pcpu(uint32_t) noexcept {
            return hv_status::unsupported;
        }

        hv_status backend::mmu_init(uint16_t, uint64_t &root_pa, uint64_t &root_token) noexcept {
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
            if (root_token == 0)
                return hv_status::invalid_arg;
            cpu = {};
            cpu.vcpu_id = vcpu_id;
            cpu.pcpu_id = -1;
            cpu.eptp = root_token;
            cpu.msr_pat = 0x0007040600070406ull;
            return hv_status::ok;
        }

        void backend::cpu_destroy(cpu_state &cpu) noexcept {
            cpu = {};
            cpu.pcpu_id = -1;
        }

        hv_status backend::cpu_bind(cpu_state &cpu, uint32_t) noexcept {
            if (cpu.eptp == 0)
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
            if (cpu.pcpu_id < 0 || cpu.eptp == 0)
                return hv_status::not_bound;
            return hv_status::unsupported;
        }

    }  // namespace vmx

}  // namespace syle
