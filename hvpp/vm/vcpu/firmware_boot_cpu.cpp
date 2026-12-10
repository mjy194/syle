#include "../../../hv/firmware_boot_cpu.h"
#include "../../../hv/mach_profile.h"
#include "../../../hv/firmware_cpu_mode.h"
#include "../../../hv/firmware_memory.h"
#include "../../../hv/firmware_cpu_mode_de.h"

bool fboot_query(const fcp_host *h, bool source, uint32_t leaf, uint32_t sub, fcp_result *out) {
    if (!out || !h || (h->basic_edx & 0x2008) != 0x2008 || !(h->extended_edx & 0x800))
        return false;
    if (!source || !fcats_supported(h))
        return false;
    const auto *profile = syle_mach_active_profile();
    const bool extended = profile->win_guest_policy;
    fcp_result r{};
    if (leaf == 0x15 || (leaf > 0x15 && leaf < 0x80000000u) || leaf > 0x80000008u) {
        *out = fcp_result{1, 1, 10000000, 0};
        return true;
    }
    if (leaf > 1 && leaf < 0x80000000u) {
        if (extended && leaf == 7 && sub == 0)
            r.b = 1u << 1; /* IA32_TSC_ADJUST */
        *out = r;
        return true;
    }
    if (!fcats_query(h, source, leaf, sub, &r))
        return false;
    if (leaf == 0)
        r.a = 0x15;
    if (leaf == 1 || (leaf > 1 && leaf < 0x80000000u) || leaf > 0x80000008u)
        r.d |= 0x2008;
    if (leaf == 0x80000001)
        r.d |= 0x800;
    if (extended) {
        /* Extended profile derives TSC from the verified invariant 10 MHz reference. */
        if (profile->high_ram && leaf == 0x80000008)
            r.a = 36u | (48u << 8);
        if (leaf == 0x80000007)
            r.d |= 1u << 8;
        if (leaf == 1)
            r.d |= h->basic_edx & ((1u << 12) | (1u << 14) | (1u << 16));
        /* These instructions use the existing GPR/XMM state. */
        if (leaf == 1)
            r.c |= h->basic_ecx & ((1u << 0) | (1u << 9) | (1u << 13) | (1u << 19) | (1u << 20) | (1u << 23));
        if (leaf == 1 && (h->basic_edx & (1u << 19)) && h->clflush_units) {
            r.d |= 1u << 19;
            r.b |= (h->clflush_units & 255) << 8;
        }
        if (leaf == 0x80000001) {
            r.c |= h->extended_ecx & ((1u << 0) | (1u << 8)); /* LAHF/SAHF and PREFETCHW */
            r.d |= h->extended_edx & (1u << 20);
        }
    }
    *out = r;
    return true;
}

bool fboot_efer_allowed(uint64_t value) { return !(value & ~UINT64_C(0x501)); }

bool fboot_cr_encoding(uint64_t q, unsigned len, const uint8_t *b, size_t n) {
    if (!b || n < len || (q & ~UINT64_C(0xf3f)))
        return false;
    unsigned at = 0, rex = 0;
    if (len == 4) {
        rex = b[at++];
        if ((rex & 0xf0) != 0x40 || (rex & 2))
            return false;
    } else if (len != 3) {
        return false;
    }
    const unsigned access = (q >> 4) & 3;
    if (access > 1 || b[at++] != 0x0f || b[at++] != (access ? 0x20 : 0x22))
        return false;
    const unsigned mod = b[at];
    return (mod & 0xc0) == 0xc0 && (((mod >> 3) & 7) + ((rex & 4) ? 8 : 0)) == (q & 15) &&
           ((mod & 7) + ((rex & 1) ? 8 : 0)) == ((q >> 8) & 15);
}

bool fboot_preemption_resume(uint64_t reason, uint64_t cs, uint64_t flags, uint64_t blocking, uint64_t pending,
                             uint64_t dr7, uint64_t event, uint64_t vector) {
    return (flags & 2) && !(flags & ~UINT64_C(0x3d7fd7)) && reason == 52 && cs && cs <= UINT16_MAX &&
           ((cs & 7) == 0 || (cs & 7) == 3) && !(flags & 0x100) && !blocking && !pending && dr7 == 0x400 && !event &&
           !vector;
}

// --- Folded from firmware_cpu_mode.cpp ---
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

// --- Folded from firmware_cpu_mode_de.cpp ---
bool fcmd_write(const cpu_control_state *s, uint64_t ram, fcm_register reg, uint64_t value, const fcmd_gate *g,
                cpu_control_state *out) {
    if (!s || !g || !out || !(g->host_leaf1_edx & 4u) || (g->primary_controls >> 32) ||
        !(g->primary_controls & (UINT64_C(1) << 23)) || g->debugctl || g->dr7 != 0x400 || g->pending_debug ||
        (g->entry_controls >> 32) || (g->exit_controls >> 32) || !(g->entry_controls & 4u) || !(g->exit_controls & 4u))
        return false;
    cpu_control_state base = *s, next{};
    const uint64_t de = (reg == FCM_CR4 ? value : s->cr4) & 8u;
    base.cr4 &= ~UINT64_C(8);
    if (!fcm_write(&base, ram, reg, reg == FCM_CR4 ? (value & ~UINT64_C(8)) : value, &next))
        return false;
    next.cr4 |= de;
    const uint64_t hardware = next.cr4 | UINT64_C(0x2000);
    if ((hardware & g->cr4_fixed0) != g->cr4_fixed0 || (hardware & ~g->cr4_fixed1))
        return false;
    *out = next;
    return true;
}
