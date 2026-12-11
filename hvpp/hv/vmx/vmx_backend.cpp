#include "vmx_backend.hpp"

#include "vmx_session.hpp"

extern "C" {
#include "../../../hv/arch/x86/vmx/host.h"
#include "../../../hv/arch/x86/vmx/host_state.h"
}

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

        exit_reason to_exit_reason(uint64_t raw_reason) noexcept {
            const uint32_t basic = static_cast<uint32_t>(raw_reason & 0xffffu);
            if (basic == 8u)
                return exit_reason::nmi_window;
            switch (vmx_classify_exit(raw_reason)) {
                case SYLE_HV_EXIT_EXCEPTION_NMI: return exit_reason::exception;
                case SYLE_HV_EXIT_EXTERNAL_IRQ: return exit_reason::ext_irq;
                case SYLE_HV_EXIT_TRIPLE_FAULT: return exit_reason::triple_fault;
                case SYLE_HV_EXIT_IRQ_WINDOW: return exit_reason::irq_window;
                case SYLE_HV_EXIT_CPUID: return exit_reason::cpuid;
                case SYLE_HV_EXIT_HLT: return exit_reason::hlt;
                case SYLE_HV_EXIT_VIRT_INSN: return exit_reason::nested;
                case SYLE_HV_EXIT_CR_ACCESS: return exit_reason::cr_access;
                case SYLE_HV_EXIT_IO: return exit_reason::io;
                case SYLE_HV_EXIT_RDMSR: return exit_reason::msr_read;
                case SYLE_HV_EXIT_WRMSR: return exit_reason::msr_write;
                case SYLE_HV_EXIT_STAGE2_FAULT:
                case SYLE_HV_EXIT_STAGE2_MISCONFIG:
                    return exit_reason::ept_npt_violation;
                default:
                    return exit_reason::unknown;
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

            constexpr uint32_t kVmcsEptp = 0x201au;
            constexpr uint32_t kVmcsExitGuestPhys = 0x2400u;
            constexpr uint32_t kVmcsGuestPat = 0x2804u;
            constexpr uint32_t kVmcsGuestEfer = 0x2806u;
            constexpr uint32_t kVmcsPrimaryControls = 0x4002u;
            constexpr uint32_t kVmcsEntryIntrInfo = 0x4016u;
            constexpr uint32_t kVmcsEntryErrCode = 0x4018u;
            constexpr uint32_t kVmcsEntryInsnLen = 0x401au;
            constexpr uint32_t kVmcsSecondaryControls = 0x401eu;
            constexpr uint32_t kVmcsExitReason = 0x4402u;
            constexpr uint32_t kVmcsExitInsnLen = 0x440cu;
            constexpr uint32_t kVmcsGuestEsLimit = 0x4800u;
            constexpr uint32_t kVmcsGuestCsLimit = 0x4802u;
            constexpr uint32_t kVmcsGuestSsLimit = 0x4804u;
            constexpr uint32_t kVmcsGuestDsLimit = 0x4806u;
            constexpr uint32_t kVmcsGuestFsLimit = 0x4808u;
            constexpr uint32_t kVmcsGuestGsLimit = 0x480au;
            constexpr uint32_t kVmcsGuestLdtrLimit = 0x480cu;
            constexpr uint32_t kVmcsGuestTrLimit = 0x480eu;
            constexpr uint32_t kVmcsGuestGdtrLimit = 0x4810u;
            constexpr uint32_t kVmcsGuestIdtrLimit = 0x4812u;
            constexpr uint32_t kVmcsGuestEsAr = 0x4814u;
            constexpr uint32_t kVmcsGuestCsAr = 0x4816u;
            constexpr uint32_t kVmcsGuestSsAr = 0x4818u;
            constexpr uint32_t kVmcsGuestDsAr = 0x481au;
            constexpr uint32_t kVmcsGuestFsAr = 0x481cu;
            constexpr uint32_t kVmcsGuestGsAr = 0x481eu;
            constexpr uint32_t kVmcsGuestLdtrAr = 0x4820u;
            constexpr uint32_t kVmcsGuestTrAr = 0x4822u;
            constexpr uint32_t kVmcsGuestSysenterCs = 0x482au;
            constexpr uint32_t kVmcsGuestEsSel = 0x0800u;
            constexpr uint32_t kVmcsGuestCsSel = 0x0802u;
            constexpr uint32_t kVmcsGuestSsSel = 0x0804u;
            constexpr uint32_t kVmcsGuestDsSel = 0x0806u;
            constexpr uint32_t kVmcsGuestFsSel = 0x0808u;
            constexpr uint32_t kVmcsGuestGsSel = 0x080au;
            constexpr uint32_t kVmcsGuestLdtrSel = 0x080cu;
            constexpr uint32_t kVmcsGuestTrSel = 0x080eu;
            constexpr uint32_t kVmcsExitQual = 0x6400u;
            constexpr uint32_t kVmcsExitGuestLinear = 0x640au;
            constexpr uint32_t kVmcsGuestCr0 = 0x6800u;
            constexpr uint32_t kVmcsGuestCr3 = 0x6802u;
            constexpr uint32_t kVmcsGuestCr4 = 0x6804u;
            constexpr uint32_t kVmcsGuestEsBase = 0x6806u;
            constexpr uint32_t kVmcsGuestCsBase = 0x6808u;
            constexpr uint32_t kVmcsGuestSsBase = 0x680au;
            constexpr uint32_t kVmcsGuestDsBase = 0x680cu;
            constexpr uint32_t kVmcsGuestFsBase = 0x680eu;
            constexpr uint32_t kVmcsGuestGsBase = 0x6810u;
            constexpr uint32_t kVmcsGuestLdtrBase = 0x6812u;
            constexpr uint32_t kVmcsGuestTrBase = 0x6814u;
            constexpr uint32_t kVmcsGuestGdtrBase = 0x6816u;
            constexpr uint32_t kVmcsGuestIdtrBase = 0x6818u;
            constexpr uint32_t kVmcsGuestDr7 = 0x681au;
            constexpr uint32_t kVmcsGuestRsp = 0x681cu;
            constexpr uint32_t kVmcsGuestRip = 0x681eu;
            constexpr uint32_t kVmcsGuestRflags = 0x6820u;
            constexpr uint32_t kVmcsGuestSysenterEsp = 0x6824u;
            constexpr uint32_t kVmcsGuestSysenterEip = 0x6826u;

            constexpr size_t kMaxEptSpaces = 16;
            constexpr size_t kMaxEptPagesPerSpace = 128;

            struct pcpu_slot {
                    bool registered{};
                    bool permanent_quarantine{};
                    uint32_t active_vcpus{};
                    uint32_t uncleared_vmcs{};
                    uint32_t owned_vmcs{};
                    backend::pcpu_transport transport{};
            };

            constinit pcpu_slot g_pcpus[backend::kMaxPcpus]{};

            pcpu_slot *find_registered_pcpu(int32_t pcpu_id) noexcept {
                if (pcpu_id < 0 || static_cast<size_t>(pcpu_id) >= backend::kMaxPcpus)
                    return nullptr;
                auto &slot = g_pcpus[static_cast<size_t>(pcpu_id)];
                return slot.registered && slot.transport.session ? &slot : nullptr;
            }

            bool vmcs_write(const lvh_ops &ops, uint32_t field, uint64_t val) noexcept {
                return ops.vmwrite && ops.vmwrite(ops.context, field, val);
            }

            bool write_seg(const lvh_ops &ops, uint32_t sel_f, uint32_t base_f, uint32_t lim_f, uint32_t ar_f,
                           const hv_seg &s) noexcept {
                return vmcs_write(ops, sel_f, s.selector) && vmcs_write(ops, base_f, s.base) &&
                       vmcs_write(ops, lim_f, s.limit) && vmcs_write(ops, ar_f, s.attr);
            }

            bool write_regs_to_vmcs(const lvh_ops &ops, const hv_gprs &g) noexcept {
                return vmcs_write(ops, kVmcsGuestRip, g.rip) && vmcs_write(ops, kVmcsGuestRsp, g.rsp) &&
                       vmcs_write(ops, kVmcsGuestRflags, g.rflags);
            }

            bool write_sregs_to_vmcs(const lvh_ops &ops, const hv_sregs &s) noexcept {
                return write_seg(ops, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit, kVmcsGuestCsAr, s.cs) &&
                       write_seg(ops, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit, kVmcsGuestDsAr, s.ds) &&
                       write_seg(ops, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit, kVmcsGuestEsAr, s.es) &&
                       write_seg(ops, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit, kVmcsGuestFsAr, s.fs) &&
                       write_seg(ops, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit, kVmcsGuestGsAr, s.gs) &&
                       write_seg(ops, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit, kVmcsGuestSsAr, s.ss) &&
                       write_seg(ops, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit, kVmcsGuestTrAr, s.tr) &&
                       write_seg(ops, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit, kVmcsGuestLdtrAr,
                                 s.ldtr) &&
                       vmcs_write(ops, kVmcsGuestGdtrBase, s.gdt_base) &&
                       vmcs_write(ops, kVmcsGuestGdtrLimit, s.gdt_limit) &&
                       vmcs_write(ops, kVmcsGuestIdtrBase, s.idt_base) &&
                       vmcs_write(ops, kVmcsGuestIdtrLimit, s.idt_limit) &&
                       vmcs_write(ops, kVmcsGuestCr0, s.cr0) && vmcs_write(ops, kVmcsGuestCr3, s.cr3) &&
                       vmcs_write(ops, kVmcsGuestCr4, s.cr4) && vmcs_write(ops, kVmcsGuestEfer, s.efer) &&
                       vmcs_write(ops, kVmcsGuestDr7, s.dr7) &&
                       vmcs_write(ops, kVmcsGuestSysenterCs, s.sysenter_cs) &&
                       vmcs_write(ops, kVmcsGuestSysenterEsp, s.sysenter_esp) &&
                       vmcs_write(ops, kVmcsGuestSysenterEip, s.sysenter_eip);
            }

            uint32_t encode_entry_intr_info(const hv_event &ev) noexcept {
                uint32_t intr_type = 0u;
                switch (ev.type) {
                    case event_type::ext_irq: intr_type = 0u; break;
                    case event_type::nmi: intr_type = 2u; break;
                    case event_type::hw_exception: intr_type = 3u; break;
                    case event_type::sw_interrupt: intr_type = 4u; break;
                }
                uint32_t info = (UINT32_C(1) << 31) | (intr_type << 8) | ev.vector;
                if (ev.has_error_code)
                    info |= (UINT32_C(1) << 11);
                return info;
            }

            bool write_event_to_vmcs(const lvh_ops &ops, const hv_event &ev) noexcept {
                if (!vmcs_write(ops, kVmcsEntryIntrInfo, encode_entry_intr_info(ev)))
                    return false;
                if (ev.has_error_code && !vmcs_write(ops, kVmcsEntryErrCode, ev.error_code))
                    return false;
                if (ev.type == event_type::sw_interrupt && !vmcs_write(ops, kVmcsEntryInsnLen, ev.insn_len))
                    return false;
                return true;
            }

            bool write_controls_to_vmcs(const lvh_ops &ops, const hv_cpu_controls &ctrl, bool irq_window) noexcept {
                uint32_t primary = UINT32_C(1) << 31;  // Activate secondary controls
                if (irq_window)
                    primary |= UINT32_C(1) << 2;
                if (ctrl.intercept_hlt)
                    primary |= UINT32_C(1) << 7;
                if (ctrl.intercept_cr3)
                    primary |= (UINT32_C(1) << 15) | (UINT32_C(1) << 16);
                if (ctrl.intercept_io)
                    primary |= UINT32_C(1) << 24;
                if (ctrl.intercept_msr)
                    primary |= UINT32_C(1) << 28;
                uint32_t secondary = UINT32_C(1) << 1;  // Enable EPT
                if (ctrl.enable_apicv)
                    secondary |= UINT32_C(1) << 0;
                return vmcs_write(ops, kVmcsPrimaryControls, primary) &&
                       vmcs_write(ops, kVmcsSecondaryControls, secondary);
            }

            bool sync_full_vmcs(const lvh_ops &ops, const backend::cpu_state &cpu) noexcept {
                if (!vmcs_write(ops, kVmcsEptp, cpu.eptp))
                    return false;
                if (!vmcs_write(ops, kVmcsGuestPat, cpu.msr_pat))
                    return false;
                if (!write_regs_to_vmcs(ops, cpu.gprs))
                    return false;
                if (!write_sregs_to_vmcs(ops, cpu.sregs))
                    return false;
                if (!write_controls_to_vmcs(ops, cpu.controls, cpu.irq_window))
                    return false;
                if (cpu.has_pending_event && !write_event_to_vmcs(ops, cpu.pending_event))
                    return false;
                return true;
            }

            struct ept_page_entry {
                    uint64_t hpa{};
                    void *va{};
                    bool live{};
            };

            struct ept_space_slot {
                    bool occupied{};
                    uint16_t space_id{};
                    uint64_t root_pa{};
                    uint64_t root_token{};
                    page_allocator_ops pages{};
                    smp_ops smp{};
                    ept_page_entry table_pages[kMaxEptPagesPerSpace]{};
                    size_t page_count{};
                    uint32_t attached_vcpus{};
                    uint32_t bound_vcpus{};
                    alignas(vmx::ept) uint8_t ept_storage[sizeof(vmx::ept)]{};
                    bool ept_constructed{};
                    bool external_backing{};
                    uint64_t active_view_token{};
                    ept_control external_ctrl{};
                    stage2_table_ops external_tables{};
                    stage2_control_ops external_ctrl_ops{};

                    vmx::ept &ept_obj() noexcept {
                        return *__builtin_launder(reinterpret_cast<vmx::ept *>(ept_storage));
                    }

                    const vmx::ept &ept_obj() const noexcept {
                        return *__builtin_launder(reinterpret_cast<const vmx::ept *>(ept_storage));
                    }
            };

            constinit ept_space_slot g_ept_spaces[kMaxEptSpaces]{};
            constinit uint64_t g_next_view_token = 1u;

            bool slot_view_valid(const void *raw, uint64_t token) noexcept {
                if (!raw || token == 0u)
                    return false;
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.occupied && slot.ept_constructed && slot.external_backing &&
                       slot.active_view_token == token;
            }

            constinit const hv::mmu_ops g_stage2_borrowed_mmu_ops{
                [](void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
                   bool large) noexcept {
                    return to_mmu_rc(static_cast<ept_space_slot *>(ctx)->ept_obj().map(gpa, hpa, sz, perm, mtype,
                                                                                       large));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz) noexcept {
                    return to_mmu_rc(static_cast<ept_space_slot *>(ctx)->ept_obj().unmap(gpa, sz));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
                    return to_mmu_rc(static_cast<ept_space_slot *>(ctx)->ept_obj().protect(gpa, sz, perm));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
                    return to_mmu_rc(static_cast<ept_space_slot *>(ctx)->ept_obj().retype(gpa, sz, mtype));
                },
                [](const void *ctx, uint64_t gpa, hv::mmu_map &out) noexcept {
                    hv_ept_mapping m{};
                    const auto r = static_cast<const ept_space_slot *>(ctx)->ept_obj().translate(gpa, m);
                    if (r == HV_EPT_OK)
                        out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                               static_cast<uint8_t>(m.memory_type)};
                    return to_mmu_rc(r);
                },
                [](void *ctx) noexcept { return static_cast<ept_space_slot *>(ctx)->ept_obj().can_edit(); },
                [](void *ctx) noexcept { return static_cast<ept_space_slot *>(ctx)->ept_obj().synchronize(); },
                [](void *ctx) noexcept { return static_cast<ept_space_slot *>(ctx)->ept_obj().publish(); },
                [](void *ctx) noexcept { return static_cast<ept_space_slot *>(ctx)->ept_obj().close(); },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().ready(); },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().failed(); },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().closed(); },
                [](const void *ctx) noexcept {
                    return static_cast<const ept_space_slot *>(ctx)->ept_obj().eptp() & ~UINT64_C(0xfff);
                },
            };

            ept_space_slot *find_ept_slot_by_root(uint64_t root_pa) noexcept {
                if (root_pa == 0)
                    return nullptr;
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    if (g_ept_spaces[i].occupied && g_ept_spaces[i].ept_constructed &&
                        !g_ept_spaces[i].ept_obj().closed() && g_ept_spaces[i].root_pa == root_pa)
                        return &g_ept_spaces[i];
                }
                return nullptr;
            }

            ept_space_slot *find_ept_slot_by_token(uint16_t space_id, uint64_t root_token) noexcept {
                if (root_token == 0)
                    return nullptr;
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    if (g_ept_spaces[i].occupied && g_ept_spaces[i].ept_constructed &&
                        !g_ept_spaces[i].ept_obj().closed() && g_ept_spaces[i].space_id == space_id &&
                        g_ept_spaces[i].root_token == root_token)
                        return &g_ept_spaces[i];
                }
                return nullptr;
            }

            ept_space_slot *find_ept_slot_by_eptp(uint64_t eptp) noexcept {
                if (eptp == 0)
                    return nullptr;
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    if (g_ept_spaces[i].occupied && g_ept_spaces[i].ept_constructed &&
                        !g_ept_spaces[i].ept_obj().closed() && g_ept_spaces[i].root_token == eptp)
                        return &g_ept_spaces[i];
                }
                return nullptr;
            }

            uint64_t slot_allocate_page(void *raw, unsigned, uint64_t) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.pages.alloc_page || slot.page_count >= kMaxEptPagesPerSpace)
                    return 0;
                uint64_t hpa = 0;
                void *va = nullptr;
                if (!slot.pages.alloc_page(slot.pages.ctx, hpa, va))
                    return 0;
                if (hpa == 0 || (hpa & 0xfffu) != 0 || !va || (reinterpret_cast<uintptr_t>(va) & 0xfffu) != 0)
                    return 0;
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live && slot.table_pages[i].hpa == hpa)
                        return 0;
                }
                auto *words = static_cast<uint64_t *>(va);
                for (size_t i = 0; i < 512; ++i)
                    words[i] = 0;
                slot.table_pages[slot.page_count++] = {hpa, va, true};
                return hpa;
            }

            uint64_t *slot_map_page(void *raw, uint64_t pa) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live && slot.table_pages[i].hpa == pa)
                        return static_cast<uint64_t *>(slot.table_pages[i].va);
                }
                return nullptr;
            }

            bool slot_owns_page(void *raw, uint64_t pa) noexcept {
                return slot_map_page(raw, pa) != nullptr;
            }

            bool slot_quiescent(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.bound_vcpus == 0;
            }

            bool slot_detached(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.bound_vcpus == 0 && slot.attached_vcpus == 0;
            }

            bool slot_invalidate(void *raw, uint64_t eptp) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.smp.broadcast_invept)
                    return false;
                return slot.smp.broadcast_invept(slot.smp.ctx, slot.space_id, eptp);
            }

            bool slot_release_tables(void *raw) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.pages.free_page)
                    return false;
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live) {
                        slot.pages.free_page(slot.pages.ctx, slot.table_pages[i].hpa, slot.table_pages[i].va);
                        slot.table_pages[i].live = false;
                    }
                }
                slot.page_count = 0;
                return true;
            }

            uint64_t slot_external_alloc(void *raw, unsigned level, uint64_t hint) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.allocate
                           ? slot.external_tables.allocate(slot.external_tables.ctx, level, hint)
                           : 0u;
            }

            uint64_t *slot_external_map(void *raw, uint64_t pa) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.map ? slot.external_tables.map(slot.external_tables.ctx, pa) : nullptr;
            }

            bool slot_external_owns(void *raw, uint64_t pa) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.owns ? slot.external_tables.owns(slot.external_tables.ctx, pa) : false;
            }

            bool slot_external_ops_quiescent(void *raw) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || !slot.external_ctrl_ops.quiescent)
                    return false;
                return slot.external_ctrl_ops.quiescent(slot.external_ctrl_ops.ctx);
            }

            bool slot_external_ops_detached(void *raw) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || slot.attached_vcpus != 0 || !slot.external_ctrl_ops.detached)
                    return false;
                return slot.external_ctrl_ops.detached(slot.external_ctrl_ops.ctx);
            }

            bool slot_external_ops_invalidate(void *raw, uint64_t eptp) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (!slot.external_ctrl_ops.invalidate)
                    return false;
                return slot.external_ctrl_ops.invalidate(slot.external_ctrl_ops.ctx, eptp);
            }

            bool slot_external_ops_release_tables(void *raw) {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || slot.attached_vcpus != 0 || !slot.external_ctrl_ops.release_tables)
                    return false;
                if (!slot.external_ctrl_ops.release_tables(slot.external_ctrl_ops.ctx))
                    return false;
                slot.root_pa = 0;
                slot.root_token = 0;
                slot.external_tables = {};
                slot.external_ctrl_ops = {};
                return true;
            }

            bool slot_external_quiescent(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || !slot.external_ctrl.quiescent)
                    return false;
                return slot.external_ctrl.quiescent(slot.external_ctrl.context);
            }

            bool slot_external_detached(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || slot.attached_vcpus != 0 || !slot.external_ctrl.detached)
                    return false;
                return slot.external_ctrl.detached(slot.external_ctrl.context);
            }

            bool slot_external_invalidate(void *raw, uint64_t eptp) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (!slot.external_ctrl.invalidate)
                    return false;
                return slot.external_ctrl.invalidate(slot.external_ctrl.context, eptp);
            }

            bool slot_external_release_tables(void *raw) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (slot.bound_vcpus != 0 || slot.attached_vcpus != 0 || !slot.external_ctrl.release_tables)
                    return false;
                if (!slot.external_ctrl.release_tables(slot.external_ctrl.context))
                    return false;
                slot.root_pa = 0;
                slot.root_token = 0;
                slot.external_ctrl = {};
                return true;
            }

            bool to_ept_mtype(mem_cache_type cache, unsigned &out) noexcept {
                switch (cache) {
                    case mem_cache_type::wb: out = 6u; return true;
                    case mem_cache_type::uc: out = 0u; return true;
                    case mem_cache_type::wc: out = 1u; return true;
                    case mem_cache_type::wt: out = 4u; return true;
                    default: return false;
                }
            }

            hv_status to_hv_status(hv_ept_result r) noexcept {
                switch (r) {
                    case HV_EPT_OK: return hv_status::ok;
                    case HV_EPT_INVALID: return hv_status::invalid_arg;
                    case HV_EPT_CONFLICT: return hv_status::busy;
                    case HV_EPT_ABSENT: return hv_status::invalid_arg;
                    case HV_EPT_RESOURCE: return hv_status::no_memory;
                    default: return hv_status::hw_fault;
                }
            }
        }  // namespace

        hv_status backend::register_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept {
            if (pcpu_id >= kMaxPcpus || !transport.session || !transport.ops)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            if (slot.registered)
                return hv_status::busy;
            slot.transport = transport;
            slot.permanent_quarantine = false;
            slot.active_vcpus = 0;
            slot.uncleared_vmcs = 0;
            slot.owned_vmcs = 0;
            slot.registered = true;
            return hv_status::ok;
        }

        hv_status backend::unregister_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            if (!slot.registered)
                return hv_status::ok;
            const auto *sess = slot.transport.session;
            if (slot.active_vcpus != 0 || slot.uncleared_vmcs != 0 || slot.owned_vmcs != 0 ||
                (sess && (sess->cpu.active || sess->cpu.page != 0 || sess->vmcs.page != 0)))
                return hv_status::busy;
            slot = {};
            return hv_status::ok;
        }

        hv_status backend::probe(hv_caps &caps) noexcept {
            caps = {};
            if (!vmx_probe_supported())
                return hv_status::unsupported;
            caps.vendor = hv_vendor::intel_vmx;
            caps.phys_addr_bits = probe_phys_addr_bits();
            return hv_status::ok;
        }

        hv_status backend::enable_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            if (!slot.registered || !slot.transport.session || !slot.transport.ops)
                return hv_status::unsupported;
            auto &sess = *slot.transport.session;
            if (sess.quarantined)
                return hv_status::invalid_state;
            if (sess.cpu.active)
                return hv_status::busy;
            if (!vmx_session(sess).open_cpu(slot.transport.ops))
                return sess.quarantined ? hv_status::invalid_state : hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::disable_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            if (!slot.registered || !slot.transport.session)
                return hv_status::unsupported;
            if (slot.active_vcpus != 0 || slot.uncleared_vmcs != 0)
                return hv_status::busy;
            auto &sess = *slot.transport.session;
            if (sess.quarantined)
                return hv_status::invalid_state;
            if (!vmx_session(sess).close())
                return hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::mmu_init(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                                    uint64_t &root_token) noexcept {
            root_pa = 0;
            root_token = 0;
            if (!ops.pages.alloc_page || !ops.pages.free_page || !ops.smp.broadcast_invept)
                return hv_status::invalid_arg;
            const unsigned phys_bits = caps.phys_addr_bits ? static_cast<unsigned>(caps.phys_addr_bits) : 48u;
            if (phys_bits < 32u || phys_bits > 52u)
                return hv_status::invalid_arg;

            ept_space_slot *slot = nullptr;
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                if (!g_ept_spaces[i].occupied) {
                    slot = &g_ept_spaces[i];
                    break;
                }
            }
            if (!slot)
                return hv_status::no_memory;

            *slot = {};
            slot->space_id = space_id;
            slot->pages = ops.pages;
            slot->smp = ops.smp;
            new (slot->ept_storage, detail::placement_tag{}) vmx::ept();
            slot->ept_constructed = true;

            const ept_caps ec{phys_bits, true, true, true, true};
            const hv_ept_pages pages{slot, slot_allocate_page, slot_map_page, slot_owns_page};
            const ept_control ctrl{slot, slot_quiescent, slot_invalidate, slot_detached, slot_release_tables};

            if (!slot->ept_obj().initialize(ec, pages, ctrl)) {
                (void)slot->ept_obj().close();
                slot->ept_obj().~ept();
                *slot = {};
                return hv_status::no_memory;
            }
            if (!slot->ept_obj().publish()) {
                (void)slot->ept_obj().close();
                slot->ept_obj().~ept();
                *slot = {};
                return hv_status::hw_fault;
            }

            slot->root_token = slot->ept_obj().eptp();
            slot->root_pa = slot->root_token & ~UINT64_C(0xfff);
            slot->occupied = true;
            root_pa = slot->root_pa;
            root_token = slot->root_token;
            return hv_status::ok;
        }

        hv_status backend::mmu_destroy(uint64_t root_pa) noexcept {
            auto *slot = find_ept_slot_by_root(root_pa);
            if (!slot)
                return hv_status::invalid_arg;
            if (slot->external_backing)
                return hv_status::invalid_state;
            if (!slot->ept_obj().close())
                return hv_status::hw_fault;
            slot->ept_obj().~ept();
            *slot = {};
            return hv_status::ok;
        }

        hv_status backend::mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) ||
                gpa + size < gpa || hpa + size < hpa)
                return hv_status::invalid_arg;
            auto *slot = find_ept_slot_by_root(root_pa);
            if (!slot)
                return hv_status::invalid_arg;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
            unsigned mtype = 0;
            if (!(perms & 1u) || !to_ept_mtype(perm.cache, mtype))
                return hv_status::invalid_arg;
            return to_hv_status(slot->ept_obj().map(gpa, hpa, size, perms, mtype, true));
        }

        hv_status backend::mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
                return hv_status::invalid_arg;
            auto *slot = find_ept_slot_by_root(root_pa);
            if (!slot)
                return hv_status::invalid_arg;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return to_hv_status(slot->ept_obj().unmap(gpa, size));
        }

        hv_status backend::mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
                return hv_status::invalid_arg;
            auto *slot = find_ept_slot_by_root(root_pa);
            if (!slot)
                return hv_status::invalid_arg;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
            if (!(perms & 1u))
                return hv_status::invalid_arg;
            return to_hv_status(slot->ept_obj().protect(gpa, size, perms));
        }

        hv_status backend::mmu_flush(uint16_t space_id, uint64_t root_token) noexcept {
            auto *slot = find_ept_slot_by_token(space_id, root_token);
            if (!slot)
                return hv_status::invalid_arg;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return slot->ept_obj().synchronize() ? hv_status::ok : hv_status::hw_fault;
        }

        hv_status backend::mmu_managed_acquire(uint32_t &out_slot) noexcept {
            out_slot = UINT32_MAX;
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                if (!g_ept_spaces[i].occupied) {
                    auto &slot = g_ept_spaces[i];
                    slot = {};
                    new (slot.ept_storage, detail::placement_tag{}) vmx::ept();
                    slot.ept_constructed = true;
                    slot.external_backing = true;
                    slot.active_view_token = 0u;
                    slot.occupied = true;
                    out_slot = static_cast<uint32_t>(i);
                    return hv_status::ok;
                }
            }
            return hv_status::no_memory;
        }

        hv_status backend::mmu_managed_init(uint32_t slot_idx, unsigned phys_addr_bits,
                                            const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                            uint64_t &out_root_pa, uint64_t &out_root_token) noexcept {
            out_root_pa = 0;
            out_root_token = 0;
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied || !s.ept_constructed || !s.external_backing)
                return hv_status::invalid_state;
            if (!s.ept_obj().closed() || s.attached_vcpus != 0 || s.bound_vcpus != 0)
                return hv_status::busy;
            if (phys_addr_bits < 32u || phys_addr_bits > 52u || !tables.allocate || !tables.map || !tables.owns ||
                !ctrl.quiescent || !ctrl.invalidate || !ctrl.detached || !ctrl.release_tables)
                return hv_status::invalid_arg;
            const stage2_table_ops prev_tables = s.external_tables;
            const stage2_control_ops prev_ctrl = s.external_ctrl_ops;
            s.external_tables = tables;
            s.external_ctrl_ops = ctrl;
            const ept_caps caps{phys_addr_bits, true, true, true, true};
            const hv_ept_pages wrapped_pages{&s, slot_external_alloc, slot_external_map, slot_external_owns};
            const ept_control wrapped_ctrl{&s, slot_external_ops_quiescent, slot_external_ops_invalidate,
                                           slot_external_ops_detached, slot_external_ops_release_tables};
            if (!s.ept_obj().initialize(caps, wrapped_pages, wrapped_ctrl)) {
                if (s.ept_obj().closed()) {
                    s.external_tables = prev_tables;
                    s.external_ctrl_ops = prev_ctrl;
                }
                return hv_status::hw_fault;
            }
            s.root_token = s.ept_obj().eptp();
            s.root_pa = s.root_token & ~UINT64_C(0xfff);
            out_root_pa = s.root_pa;
            out_root_token = s.root_token;
            return hv_status::ok;
        }

        hv_status backend::mmu_managed_borrow(uint32_t slot_idx, hv::mmu &out) noexcept {
            out = {};
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied || !s.ept_constructed || !s.external_backing)
                return hv_status::invalid_state;
            if (s.active_view_token != 0u)
                return hv_status::busy;
            if (g_next_view_token == 0u)
                return hv_status::invalid_state;
            const uint64_t token = g_next_view_token++;
            s.active_view_token = token;
            out = hv::mmu(&s, &g_stage2_borrowed_mmu_ops, &slot_view_valid, token);
            return hv_status::ok;
        }

        void backend::mmu_managed_revoke(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return;
            auto &s = g_ept_spaces[slot_idx];
            if (s.occupied && s.external_backing)
                s.active_view_token = 0u;
        }

        bool backend::mmu_managed_can_edit(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return false;
            auto &s = g_ept_spaces[slot_idx];
            return s.occupied && s.ept_constructed && s.ept_obj().can_edit();
        }

        hv::mmu_rc backend::mmu_managed_translate(uint32_t slot_idx, uint64_t gpa, hv::mmu_map &out) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return hv::mmu_rc::inval;
            const auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied || !s.ept_constructed)
                return hv::mmu_rc::inval;
            hv_ept_mapping m{};
            const auto r = s.ept_obj().translate(gpa, m);
            if (r == HV_EPT_OK)
                out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                       static_cast<uint8_t>(m.memory_type)};
            return to_mmu_rc(r);
        }

        uint64_t backend::mmu_managed_root_token(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return 0u;
            const auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied || !s.ept_constructed || !s.external_backing || s.ept_obj().closed())
                return 0u;
            return s.root_token;
        }

        hv_status backend::mmu_managed_close(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied || !s.ept_constructed || !s.external_backing)
                return hv_status::invalid_state;
            if (s.attached_vcpus != 0 || s.bound_vcpus != 0)
                return hv_status::busy;
            if (!s.ept_obj().closed() && !s.ept_obj().close())
                return hv_status::hw_fault;
            s.root_pa = 0;
            s.root_token = 0;
            s.external_ctrl = {};
            s.external_tables = {};
            s.external_ctrl_ops = {};
            return hv_status::ok;
        }

        hv_status backend::mmu_managed_release(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            auto &s = g_ept_spaces[slot_idx];
            if (!s.occupied)
                return hv_status::ok;
            if (!s.external_backing)
                return hv_status::invalid_state;
            if (s.attached_vcpus != 0 || s.bound_vcpus != 0 || s.active_view_token != 0u || !s.ept_obj().closed())
                return hv_status::busy;
            s.ept_obj().~ept();
            s = {};
            return hv_status::ok;
        }

        backend::stage2_space::~stage2_space() noexcept {
            if (_slot != kInvalidSlot)
                __builtin_trap();
        }

        hv_status backend::stage2_space::acquire() noexcept {
            if (_slot != kInvalidSlot)
                return hv_status::busy;
            return mmu_managed_acquire(_slot);
        }

        hv_status backend::stage2_space::borrow_mmu(hv::mmu &out) noexcept {
            return mmu_managed_borrow(_slot, out);
        }

        void backend::stage2_space::revoke_mmu() noexcept {
            mmu_managed_revoke(_slot);
        }

        hv_status backend::stage2_space::init(const ept_caps &caps, const hv_ept_pages &pages,
                                              const ept_control &ctrl, uint64_t &out_eptp) noexcept {
            out_eptp = 0;
            if (_slot >= kMaxEptSpaces)
                return hv_status::invalid_state;
            auto &s = g_ept_spaces[_slot];
            if (!s.occupied || !s.ept_constructed || !s.external_backing)
                return hv_status::invalid_state;
            if (!s.ept_obj().closed() || s.attached_vcpus != 0 || s.bound_vcpus != 0)
                return hv_status::busy;
            if (!pages.allocate || !pages.map || !pages.owns || !ctrl.quiescent || !ctrl.invalidate ||
                !ctrl.detached || !ctrl.release_tables)
                return hv_status::invalid_arg;
            const ept_control prev_ctrl = s.external_ctrl;
            s.external_ctrl = ctrl;
            const ept_control wrapped{&s, slot_external_quiescent, slot_external_invalidate, slot_external_detached,
                                      slot_external_release_tables};
            if (!s.ept_obj().initialize(caps, pages, wrapped)) {
                if (s.ept_obj().closed())
                    s.external_ctrl = prev_ctrl;
                return hv_status::hw_fault;
            }
            s.root_token = s.ept_obj().eptp();
            s.root_pa = s.root_token & ~UINT64_C(0xfff);
            out_eptp = s.root_token;
            return hv_status::ok;
        }

        bool backend::stage2_space::can_edit() const noexcept {
            return mmu_managed_can_edit(_slot);
        }

        hv::mmu_rc backend::stage2_space::translate(uint64_t gpa, hv::mmu_map &out) const noexcept {
            return mmu_managed_translate(_slot, gpa, out);
        }

        hv_status backend::stage2_space::close() noexcept {
            return mmu_managed_close(_slot);
        }

        hv_status backend::stage2_space::release() noexcept {
            if (_slot == kInvalidSlot)
                return hv_status::ok;
            const auto st = mmu_managed_release(_slot);
            if (st == hv_status::ok)
                _slot = kInvalidSlot;
            return st;
        }

        hv_status backend::cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept {
            if (root_token == 0)
                return hv_status::invalid_arg;
            cpu = {};
            cpu.vcpu_id = vcpu_id;
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            cpu.eptp = root_token;
            cpu.msr_pat = 0x0007040600070406ull;
            if (auto *es = find_ept_slot_by_eptp(root_token)) {
                ++es->attached_vcpus;
                cpu.ept_tracked = true;
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_destroy(cpu_state &cpu) noexcept {
            if (cpu.pcpu_id >= 0)
                return hv_status::busy;
            if (cpu.vmcs_active_pcpu >= 0) {
                auto *active_slot = find_registered_pcpu(cpu.vmcs_active_pcpu);
                if (!active_slot || !active_slot->transport.session ||
                    !active_slot->transport.session->owner.vmclear)
                    return hv_status::hw_fault;
                auto &owner = active_slot->transport.session->owner;
                if (!owner.vmclear(owner.context, cpu.vmcs_pa))
                    return hv_status::hw_fault;
                cpu.vmcs_active_pcpu = -1;
                if (active_slot->uncleared_vmcs > 0)
                    --active_slot->uncleared_vmcs;
                if (active_slot->uncleared_vmcs == 0 && !active_slot->permanent_quarantine)
                    active_slot->transport.session->quarantined = false;
            }
            if (cpu.vmcs_pa != 0) {
                auto *slot = find_registered_pcpu(cpu.vmcs_owner_pcpu);
                if (!slot || !slot->transport.session || !slot->transport.session->owner.memory.release)
                    return hv_status::hw_fault;
                auto &mem = slot->transport.session->owner.memory;
                if (!mem.release(mem.context, cpu.vmcs_pa))
                    return hv_status::hw_fault;
                if (slot->owned_vmcs > 0)
                    --slot->owned_vmcs;
                cpu.vmcs_pa = 0;
                cpu.vmcs_owner_pcpu = -1;
            }
            if (cpu.ept_tracked) {
                if (auto *es = find_ept_slot_by_eptp(cpu.eptp)) {
                    if (es->attached_vcpus > 0)
                        --es->attached_vcpus;
                }
                cpu.ept_tracked = false;
            }
            cpu = {};
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            return hv_status::ok;
        }

        hv_status backend::cpu_bind(cpu_state &cpu, uint32_t pcpu_id) noexcept {
            if (cpu.eptp == 0 || cpu.vmcs_active_pcpu >= 0)
                return hv_status::invalid_state;
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            if (!slot.registered || !slot.transport.session)
                return hv_status::unsupported;
            auto &sess = *slot.transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;

            if (cpu.vmcs_pa == 0) {
                if (!sess.owner.memory.allocate)
                    return hv_status::invalid_state;
                const uint64_t pa = sess.owner.memory.allocate(sess.owner.memory.context);
                if (pa == 0)
                    return hv_status::no_memory;
                if ((pa & ~UINT64_C(4095)) == (sess.cpu.page & ~UINT64_C(4095))) {
                    slot.permanent_quarantine = true;
                    sess.quarantined = true;
                    return hv_status::hw_fault;
                }
                if (!vmx_region_initialize(pa, sess.basic, sess.caps.physical_bits, &sess.owner.memory)) {
                    if (!sess.owner.memory.release || !sess.owner.memory.release(sess.owner.memory.context, pa)) {
                        cpu.vmcs_pa = pa;
                        cpu.vmcs_owner_pcpu = static_cast<int32_t>(pcpu_id);
                        ++slot.owned_vmcs;
                        slot.permanent_quarantine = true;
                        sess.quarantined = true;
                    }
                    return hv_status::hw_fault;
                }
                cpu.vmcs_pa = pa;
                cpu.vmcs_owner_pcpu = static_cast<int32_t>(pcpu_id);
                ++slot.owned_vmcs;
            }

            vmx_vmcs_resource vmcs_res{cpu.vmcs_pa, cpu.eptp, false};
            if (!vmx_vmcs_select(&sess.cpu, &vmcs_res, &sess.owner))
                return hv_status::hw_fault;
            if (!sync_full_vmcs(sess.owner, cpu)) {
                if (!sess.owner.vmclear || !sess.owner.vmclear(sess.owner.context, cpu.vmcs_pa)) {
                    cpu.vmcs_active_pcpu = static_cast<int32_t>(pcpu_id);
                    ++slot.uncleared_vmcs;
                    sess.quarantined = true;
                }
                return hv_status::hw_fault;
            }
            cpu.pcpu_id = static_cast<int32_t>(pcpu_id);
            cpu.vmcs_cleared = false;
            ++slot.active_vcpus;
            if (auto *es = find_ept_slot_by_eptp(cpu.eptp))
                ++es->bound_vcpus;
            return hv_status::ok;
        }

        hv_status backend::cpu_unbind(cpu_state &cpu) noexcept {
            if (cpu.pcpu_id < 0)
                return hv_status::invalid_state;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;

            if (cpu.vmcs_pa != 0) {
                if (!cpu.vmcs_cleared) {
                    if (!sess.owner.vmclear || !sess.owner.vmclear(sess.owner.context, cpu.vmcs_pa))
                        return hv_status::hw_fault;
                    cpu.vmcs_cleared = true;
                }
                if (!sess.owner.invept || !sess.owner.invept(sess.owner.context, cpu.eptp))
                    return hv_status::hw_fault;
            }

            if (slot->active_vcpus > 0)
                --slot->active_vcpus;
            if (auto *es = find_ept_slot_by_eptp(cpu.eptp)) {
                if (es->bound_vcpus > 0)
                    --es->bound_vcpus;
            }
            cpu.pcpu_id = -1;
            cpu.vmcs_cleared = false;
            return hv_status::ok;
        }

        hv_status backend::cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept {
            out = cpu.gprs;
            return hv_status::ok;
        }

        hv_status backend::cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!write_regs_to_vmcs(slot->transport.session->owner, in))
                    return hv_status::hw_fault;
            }
            cpu.gprs = in;
            return hv_status::ok;
        }

        hv_status backend::cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept {
            out = cpu.sregs;
            return hv_status::ok;
        }

        hv_status backend::cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!write_sregs_to_vmcs(slot->transport.session->owner, in))
                    return hv_status::hw_fault;
            }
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
            if (msr == kMsrPat) {
                if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                    if (!vmcs_write(slot->transport.session->owner, kVmcsGuestPat, val))
                        return hv_status::hw_fault;
                }
                cpu.msr_pat = val;
                return hv_status::ok;
            }
            switch (msr) {
                case kMsrStar: cpu.msr_star = val; return hv_status::ok;
                case kMsrLstar: cpu.msr_lstar = val; return hv_status::ok;
                case kMsrCstar: cpu.msr_cstar = val; return hv_status::ok;
                case kMsrSfmask: cpu.msr_sfmask = val; return hv_status::ok;
                case kMsrApicBase: cpu.msr_apic_base = val; return hv_status::ok;
                default: return hv_status::unsupported;
            }
        }

        hv_status backend::cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!write_controls_to_vmcs(slot->transport.session->owner, ctrl, cpu.irq_window))
                    return hv_status::hw_fault;
            }
            cpu.controls = ctrl;
            return hv_status::ok;
        }

        hv_status backend::cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!write_event_to_vmcs(slot->transport.session->owner, ev))
                    return hv_status::hw_fault;
            }
            cpu.pending_event = ev;
            cpu.has_pending_event = true;
            return hv_status::ok;
        }

        hv_status backend::cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!write_controls_to_vmcs(slot->transport.session->owner, cpu.controls, enable))
                    return hv_status::hw_fault;
            }
            cpu.irq_window = enable;
            return hv_status::ok;
        }

        hv_status backend::cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept {
            out_exit = {};
            if (cpu.pcpu_id < 0 || cpu.eptp == 0)
                return hv_status::not_bound;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot || !slot->transport.enter || !slot->transport.vmread)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            if (cpu.has_pending_event && !write_event_to_vmcs(sess.owner, cpu.pending_event))
                return hv_status::hw_fault;
            if (!slot->transport.enter(slot->transport.run_ctx))
                return hv_status::hw_fault;
            cpu.has_pending_event = false;

            uint64_t raw_reason = 0;
            uint64_t qual = 0;
            uint64_t insn_len = 0;
            uint64_t guest_linear = 0;
            uint64_t guest_phys = 0;
            if (!slot->transport.vmread(slot->transport.run_ctx, kVmcsExitReason, &raw_reason))
                return hv_status::hw_fault;
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsExitQual, &qual);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsExitInsnLen, &insn_len);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsExitGuestLinear, &guest_linear);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsExitGuestPhys, &guest_phys);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsGuestRip, &cpu.gprs.rip);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsGuestRsp, &cpu.gprs.rsp);
            (void)slot->transport.vmread(slot->transport.run_ctx, kVmcsGuestRflags, &cpu.gprs.rflags);

            out_exit.reason = to_exit_reason(raw_reason);
            out_exit.qual = qual;
            out_exit.insn_len = static_cast<uint32_t>(insn_len);
            out_exit.guest_linear = guest_linear;
            out_exit.guest_phys = guest_phys;
            return hv_status::ok;
        }

    }  // namespace vmx

}  // namespace syle
