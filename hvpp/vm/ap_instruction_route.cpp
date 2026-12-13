#include "ap_instruction_route.h"
#include "ap_runtime.h"
#include "entry_adapters.h"
#include "firmware_dispatch.h"
#include "hv_access.h"

#ifdef SYLE_AP_NATIVE_ENTRY
extern "C" {
#include "../../hv/core/firmware_ap.h"
#include "../../hv/firmware_cpu_mode.h"
#include "../../hv/firmware_tsc_read.h"

bool firmware_ap_mmio(void);
bool firmware_ap_route_debug_pf(void);
bool firmware_ap_cr_exit(uint64_t length, uint64_t qualification);
bool firmware_ap_cache_exit(uint64_t length, uint64_t qualification);
bool firmware_ap_debug_exit(uint64_t length, uint64_t qualification);
bool firmware_ap_halt_exit(uint64_t length);
bool firmware_ap_pause_exit(uint64_t length);
bool firmware_ap_pio_exit(const cpu_instruction *);
bool firmware_ap_cpuid_query(void *, uint32_t, uint32_t, cpu_cpuid_result *);
bool firmware_ap_tsc_sample(void *, uint64_t *);
bool firmware_ap_msr_exit(const cpu_instruction *);
bool firmware_ap_route_nested_msr(uint32_t index);
bool firmware_ap_route_nested(const cpu_instruction *);
}

namespace {
struct ap_gp_ctx {
    firmware_ap_cpu *ap;
    bool handoff;
};

bool ap_read_ctx(void *, uint32_t field, uint64_t *value) {
    return syle::vm::vmcs_read(field, value);
}

bool ap_inject_gp(void *raw) {
    auto &c = *static_cast<ap_gp_ctx *>(raw);
    const syle_ap_event_ops ops{ap_read_ctx, syle::vm::vmcs_pic_write};
    return syle_ap_msr_gp(&c.ap->execution, c.handoff, &ops);
}
}  // namespace

bool syle_route_ap_instruction(firmware_ap_cpu *ap, bool handoff, bool nested_enabled, bool debug_pf,
                               bool windows_policy, bool runtime_smp, const ftsc_state *tsc, const char **step) {
    const auto reason = ap->last_reason;
    const auto rip = ap->last_rip;
    const auto qualification = ap->last_qual;
    const auto cr4 = ap->execution.mode.cr4;
    const bool ia32e = ap->execution.mode.ia32e;
    auto *gpr = ap->execution.native.gpr;

    if (reason == 52)
        return syle_firmware_ap_timer(syle_hv_timer_shift(), syle::vm::vmcs_write);
    if (reason == 48)
        return firmware_ap_mmio();
    if (!reason && debug_pf)
        return firmware_ap_route_debug_pf();
    uint64_t length;
    if (!syle::vm::vmcs_read(0x440c, &length)) {
        *step = "dispatch.read_length";
        return false;
    }
    if (!length || length > 15) {
        *step = "dispatch.invalid_length";
        return false;
    }
    cpu_instruction instruction{gpr, rip, length, qualification, reason, cr4};
    const auto index = static_cast<uint32_t>(gpr[2]);
    switch (reason) {
        case 10: {
            ap_gp_ctx gp_ctx{ap, handoff};
            const cpu_instruction_io io{&gp_ctx, ap_read_ctx, syle::vm::vmcs_pic_write, ap_inject_gp};
            return cpu_instruction_cpuid(&instruction, &io, firmware_ap_cpuid_query);
        }
        case 12:
            return firmware_ap_halt_exit(length);
        case 14:
            return handoff && ia32e && syle_vm_invlpg(gpr, rip, qualification, length,
                windows_policy ? ap->win_tsc.sequence != 0 : runtime_smp && ap->tsc_sequence != 0);
        case 15:
            if (windows_policy) {
                ap_gp_ctx gp_ctx{ap, handoff};
                return syle_ap_rdpmc_exit(ap, length, syle::vm::vmcs_read, syle::vm::vmcs_pic_write,
                                          &gp_ctx, ap_inject_gp);
            }
            break;
        case 16: {
            if (!tsc || !ftsc_handles(tsc, reason, index))
                return false;
            ap_gp_ctx gp_ctx{ap, handoff};
            const cpu_instruction_io io{&gp_ctx, ap_read_ctx, syle::vm::vmcs_pic_write, ap_inject_gp};
            const cpu_tsc_binding binding{tsc->origin, windows_policy ? &ap->tsc_adjustment : nullptr,
                                          firmware_ap_tsc_sample};
            return cpu_instruction_tsc(&instruction, &io, &binding);
        }
        case 28:
            return firmware_ap_cr_exit(length, qualification);
        case 29:
            return firmware_ap_debug_exit(length, qualification);
        case 30:
            if (handoff)
                return firmware_ap_pio_exit(&instruction);
            break;
        case 31:
        case 32:
            if (nested_enabled && reason == 31 && firmware_ap_route_nested_msr(index))
                return firmware_ap_route_nested(&instruction);
            if (tsc && ftsc_handles(tsc, reason, index)) {
                ap_gp_ctx gp_ctx{ap, handoff};
                const cpu_instruction_io io{&gp_ctx, ap_read_ctx, syle::vm::vmcs_pic_write, ap_inject_gp};
                const cpu_tsc_binding binding{tsc->origin, windows_policy ? &ap->tsc_adjustment : nullptr,
                                              firmware_ap_tsc_sample};
                return cpu_instruction_tsc(&instruction, &io, &binding);
            }
            return firmware_ap_msr_exit(&instruction);
        case 40:
            return firmware_ap_pause_exit(length);
        case 54:
            return firmware_ap_cache_exit(length, qualification);
        case 55:
            if (windows_policy) {
                uint64_t flags;
                if (length != 3 || !(cr4 & FCM_OSXSAVE) || !syle::vm::vmcs_read(0x6820, &flags))
                    return false;
                const uint64_t value = (uint64_t(static_cast<uint32_t>(gpr[3])) << 32) |
                                       static_cast<uint32_t>(gpr[0]);
                if (!fcm_xcr0_write(&ap->execution.native.guest_xcr0, index, value)) {
                    ap_gp_ctx gp_ctx{ap, handoff};
                    return ap_inject_gp(&gp_ctx);
                }
                ap->execution.native.guest_xcr0_dirty = true;
                return (!(flags & 0x10000) || syle::vm::vmcs_write(0x6820, flags & ~UINT64_C(0x10000))) &&
                       syle::vm::vmcs_write(0x681e, rip + length);
            }
            break;
        default:
            if (nested_enabled && ((reason >= 19 && reason <= 27) || reason == 50 || reason == 53))
                return firmware_ap_route_nested(&instruction);
            break;
    }
    *step = "dispatch.unhandled_exit";
    return false;
}
#endif
