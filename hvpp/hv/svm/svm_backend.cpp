#include "svm_backend.hpp"

namespace syle {

    namespace {

        bool svm_probe_supported() noexcept {
            return detect_host_vendor() == hv_vendor::amd_svm;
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

        constinit const hv_backend_ops g_svm_backend{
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

    const hv_backend_ops &svm_backend_ops() noexcept {
        return g_svm_backend;
    }

}  // namespace syle
