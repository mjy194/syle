#include "../../../hv/firmware_cpu_mode.h"
#include "../../../hv/firmware_memory.h"
#include "../../../hv/mach_profile.h"

namespace {
constexpr uint64_t kPe = UINT64_C(1);
constexpr uint64_t kPg = UINT64_C(1) << 31;
constexpr uint64_t kPae = UINT64_C(1) << 5;
constexpr uint64_t kLme = UINT64_C(0x100);
constexpr uint64_t kLma = UINT64_C(0x400);

uint64_t cr4_allowed(const syle_mach_profile *profile) {
    if (profile->win_guest_policy)
        return UINT64_C(0x7f0) | FCM_FSGSBASE | FCM_OSXSAVE; /* CR4.PCE gates user RDPMC */
    if (profile->boot_linux)
        return UINT64_C(0x6f0);
    return UINT64_C(0x660);
}

bool valid(const cpu_control_state *s, uint64_t ram, const syle_mach_profile *profile) {
    const bool cr3_bad = profile->high_ram ? !fwm_ram_range(s->cr3, 4096) : (s->cr3 > ram - 4096);
    if (ram < 4096 || (ram & 4095) || ram > UINT64_C(0xc0000000) || (s->cr0 & ~UINT64_C(0xe005003f)) ||
        !(s->cr0 & 16) || (s->cr4 & ~cr4_allowed(profile)) || (s->efer & ~UINT64_C(0xd01)) || (s->cr3 & 4095) ||
        cr3_bad)
        return false;
    if ((s->cr0 & kPg) && !(s->cr0 & kPe))
        return false;
    if ((s->cr0 & (1ull << 29)) && !(s->cr0 & (1ull << 30)))
        return false;
    const bool lm = (s->cr0 & kPg) && (s->efer & kLme);
    return (!lm || (s->cr4 & kPae)) && s->ia32e == lm && !!(s->efer & kLma) == lm;
}
} // namespace

bool fcm_write(const cpu_control_state *s, uint64_t ram, fcm_register reg, uint64_t v, cpu_control_state *out) {
    const auto *profile = syle_mach_active_profile();
    if (!s || !out || !valid(s, ram, profile))
        return false;
    cpu_control_state n = *s;
    switch (reg) {
        case FCM_CR0:
            /* No CS.L input: this tiny-ROM profile never exits long mode. */
            if (s->ia32e && !(v & kPg))
                return false;
            /* Intel SDM MOV to CR: ET is hardwired to one; clearing is ignored. */
            n.cr0 = v | UINT64_C(0x10);
            break;
        case FCM_CR3:
            n.cr3 = v;
            break;
        case FCM_CR4:
            n.cr4 = v;
            break;
        case FCM_EFER:
            if ((v & kLma) != (s->efer & kLma) || ((s->cr0 & kPg) && ((v ^ s->efer) & kLme)))
                return false;
            n.efer = v;
            break;
        default:
            return false;
    }
    n.ia32e = (n.cr0 & kPg) && (n.efer & kLme);
    n.efer = (n.efer & ~kLma) | (n.ia32e ? kLma : 0);
    if (!valid(&n, ram, profile))
        return false;
    *out = n;
    return true;
}
