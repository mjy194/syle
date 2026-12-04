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

        constinit const hv_backend_ops g_svm_backend{
            hv_vendor::amd_svm,
            "amd-svm",
            svm_probe_supported,
            svm_encode_field,
            svm_decode_field,
            nullptr,
            false,
        };

    }  // namespace

    const hv_backend_ops &svm_backend_ops() noexcept {
        return g_svm_backend;
    }

}  // namespace syle
