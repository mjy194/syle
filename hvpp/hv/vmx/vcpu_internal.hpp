#pragma once

#include "vmx_backend.hpp"
#include "../backend/l2_config.hpp"

extern "C" {
#include "hw/host.h"
}

namespace syle::vmx {

    // Shared VMCS / VMX MSR field encodings for vcpu.cpp and vcpu_nested.cpp.
    inline constexpr uint32_t kMsrEfer = 0xc0000080u;
    inline constexpr uint32_t kMsrStar = 0xc0000081u;
    inline constexpr uint32_t kMsrLstar = 0xc0000082u;
    inline constexpr uint32_t kMsrCstar = 0xc0000083u;
    inline constexpr uint32_t kMsrSfmask = 0xc0000084u;
    inline constexpr uint32_t kMsrFsBase = 0xc0000100u;
    inline constexpr uint32_t kMsrGsBase = 0xc0000101u;
    inline constexpr uint32_t kMsrKernelGsBase = 0xc0000102u;
    inline constexpr uint32_t kMsrTscAux = 0xc0000103u;
    inline constexpr uint32_t kMsrPat = 0x00000277u;
    inline constexpr uint32_t kMsrApicBase = 0x0000001bu;
    inline constexpr uint32_t kMsrSysenterCs = 0x00000174u;
    inline constexpr uint32_t kMsrSysenterEsp = 0x00000175u;
    inline constexpr uint32_t kMsrSysenterEip = 0x00000176u;

    inline constexpr uint32_t kMsrVmxBasic = 0x00000480u;
    inline constexpr uint32_t kMsrVmxPinbasedCtls = 0x00000481u;
    inline constexpr uint32_t kMsrVmxProcbasedCtls = 0x00000482u;
    inline constexpr uint32_t kMsrVmxExitCtls = 0x00000483u;
    inline constexpr uint32_t kMsrVmxEntryCtls = 0x00000484u;
    inline constexpr uint32_t kMsrVmxProcbasedCtls2 = 0x0000048bu;
    inline constexpr uint32_t kMsrVmxTruePinbasedCtls = 0x0000048du;
    inline constexpr uint32_t kMsrVmxTrueProcbasedCtls = 0x0000048eu;
    inline constexpr uint32_t kMsrVmxTrueExitCtls = 0x0000048fu;
    inline constexpr uint32_t kMsrVmxTrueEntryCtls = 0x00000490u;

    inline constexpr uint32_t kVmcsMsrBitmapAddr = 0x2004u;
    inline constexpr uint32_t kVmcsExitMsrStoreAddr = 0x2006u;
    inline constexpr uint32_t kVmcsEntryMsrLoadAddr = 0x200au;
    inline constexpr uint32_t kVmcsEptp = 0x201au;
    inline constexpr uint32_t kVmcsLinkPtr = 0x2800u;
    inline constexpr uint32_t kVmcsPinControls = 0x4000u;
    inline constexpr uint32_t kVmcsExceptionBitmap = 0x4004u;
    inline constexpr uint32_t kVmcsExitControls = 0x400cu;
    inline constexpr uint32_t kVmcsEntryControls = 0x4012u;
    inline constexpr uint32_t kVmcsGuestInterruptibility = 0x4824u;
    inline constexpr uint32_t kVmcsGuestActivityState = 0x4826u;
    inline constexpr uint32_t kVmcsCr0Mask = 0x6000u;
    inline constexpr uint32_t kVmcsCr4Mask = 0x6002u;
    inline constexpr uint32_t kVmcsCr0ReadShadow = 0x6004u;
    inline constexpr uint32_t kVmcsCr4ReadShadow = 0x6006u;
    inline constexpr uint32_t kVmcsExitMsrStoreCount = 0x400eu;
    inline constexpr uint32_t kVmcsEntryMsrLoadCount = 0x4014u;
    inline constexpr uint32_t kVmcsGuestPat = 0x2804u;
    inline constexpr uint32_t kVmcsGuestEfer = 0x2806u;
    inline constexpr uint32_t kVmcsPrimaryControls = 0x4002u;
    inline constexpr uint32_t kVmcsEntryIntrInfo = 0x4016u;
    inline constexpr uint32_t kVmcsEntryErrCode = 0x4018u;
    inline constexpr uint32_t kVmcsEntryInsnLen = 0x401au;
    inline constexpr uint32_t kVmcsSecondaryControls = 0x401eu;
    inline constexpr uint32_t kVmcsGuestEsLimit = 0x4800u;
    inline constexpr uint32_t kVmcsGuestCsLimit = 0x4802u;
    inline constexpr uint32_t kVmcsGuestSsLimit = 0x4804u;
    inline constexpr uint32_t kVmcsGuestDsLimit = 0x4806u;
    inline constexpr uint32_t kVmcsGuestFsLimit = 0x4808u;
    inline constexpr uint32_t kVmcsGuestGsLimit = 0x480au;
    inline constexpr uint32_t kVmcsGuestLdtrLimit = 0x480cu;
    inline constexpr uint32_t kVmcsGuestTrLimit = 0x480eu;
    inline constexpr uint32_t kVmcsGuestGdtrLimit = 0x4810u;
    inline constexpr uint32_t kVmcsGuestIdtrLimit = 0x4812u;
    inline constexpr uint32_t kVmcsGuestEsAr = 0x4814u;
    inline constexpr uint32_t kVmcsGuestCsAr = 0x4816u;
    inline constexpr uint32_t kVmcsGuestSsAr = 0x4818u;
    inline constexpr uint32_t kVmcsGuestDsAr = 0x481au;
    inline constexpr uint32_t kVmcsGuestFsAr = 0x481cu;
    inline constexpr uint32_t kVmcsGuestGsAr = 0x481eu;
    inline constexpr uint32_t kVmcsGuestLdtrAr = 0x4820u;
    inline constexpr uint32_t kVmcsGuestTrAr = 0x4822u;
    inline constexpr uint32_t kVmcsGuestSysenterCs = 0x482au;
    inline constexpr uint32_t kVmcsGuestPreemptTimer = 0x482eu;
    inline constexpr uint32_t kVmcsGuestEsSel = 0x0800u;
    inline constexpr uint32_t kVmcsGuestCsSel = 0x0802u;
    inline constexpr uint32_t kVmcsGuestSsSel = 0x0804u;
    inline constexpr uint32_t kVmcsGuestDsSel = 0x0806u;
    inline constexpr uint32_t kVmcsGuestFsSel = 0x0808u;
    inline constexpr uint32_t kVmcsGuestGsSel = 0x080au;
    inline constexpr uint32_t kVmcsGuestLdtrSel = 0x080cu;
    inline constexpr uint32_t kVmcsGuestTrSel = 0x080eu;
    inline constexpr uint32_t kVmcsGuestCr0 = 0x6800u;
    inline constexpr uint32_t kVmcsGuestCr3 = 0x6802u;
    inline constexpr uint32_t kVmcsGuestCr4 = 0x6804u;
    inline constexpr uint32_t kVmcsGuestEsBase = 0x6806u;
    inline constexpr uint32_t kVmcsGuestCsBase = 0x6808u;
    inline constexpr uint32_t kVmcsGuestSsBase = 0x680au;
    inline constexpr uint32_t kVmcsGuestDsBase = 0x680cu;
    inline constexpr uint32_t kVmcsGuestFsBase = 0x680eu;
    inline constexpr uint32_t kVmcsGuestGsBase = 0x6810u;
    inline constexpr uint32_t kVmcsGuestLdtrBase = 0x6812u;
    inline constexpr uint32_t kVmcsGuestTrBase = 0x6814u;
    inline constexpr uint32_t kVmcsGuestGdtrBase = 0x6816u;
    inline constexpr uint32_t kVmcsGuestIdtrBase = 0x6818u;
    inline constexpr uint32_t kVmcsGuestDr7 = 0x681au;
    inline constexpr uint32_t kVmcsGuestRsp = 0x681cu;
    inline constexpr uint32_t kVmcsGuestRip = 0x681eu;
    inline constexpr uint32_t kVmcsGuestRflags = 0x6820u;
    inline constexpr uint32_t kVmcsGuestSysenterEsp = 0x6824u;
    inline constexpr uint32_t kVmcsGuestSysenterEip = 0x6826u;

    // Pure stateless VMCS/register encoding helpers (zero private access to vcpu/pcpu).
    namespace vmcs_codec {
        bool vmcs_write(const lvh_ops &ops, uint32_t field, uint64_t val) noexcept;
        bool write_seg(const lvh_ops &ops, uint32_t sel_f, uint32_t base_f, uint32_t lim_f, uint32_t ar_f,
                       const hv_seg &seg) noexcept;
        bool write_regs_to_vmcs(const lvh_ops &ops, const hv_gprs &g) noexcept;
        bool write_sregs_to_vmcs(const lvh_ops &ops, const hv_sregs &s) noexcept;
        uint32_t adjust_vmx_control(const lvh_ops &ops, uint32_t basic_msr, uint32_t true_msr,
                                    uint32_t desired) noexcept;
        bool write_host_state_to_vmcs(const lvh_ops &ops, const lvh_host &h) noexcept;
        bool read_seg_from_vmcs(const pcpu &slot, uint32_t sel_f, uint32_t base_f, uint32_t lim_f,
                                uint32_t ar_f, hv_seg &seg, bool strict) noexcept;
        void sync_gprs_to_native(const hv_gprs &in, uint64_t *native_gpr) noexcept;
        void sync_gprs_from_native(hv_gprs &out, const uint64_t *native_gpr) noexcept;
    }  // namespace vmcs_codec

}  // namespace syle::vmx
