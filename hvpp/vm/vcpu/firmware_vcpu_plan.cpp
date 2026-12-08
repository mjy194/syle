#include "../../../hv/firmware_vcpu_plan.h"
#include "../../../hv/mach_profile.h"

namespace {
constexpr uint32_t bit32(unsigned n) { return UINT32_C(1) << n; }

bool ctl(uint64_t caps, uint32_t want, uint32_t supported, uint32_t *out) {
    const uint32_t v = want | static_cast<uint32_t>(caps);
    if ((v & ~static_cast<uint32_t>(caps >> 32)) || (v & ~supported))
        return false;
    *out = v;
    return true;
}

bool add(lvp_plan *p, uint32_t e, uint64_t v) {
    if (p->count == LVP_MAX_FIELDS)
        return false;
    p->fields[p->count++] = lvp_field{e, v};
    return true;
}
} // namespace

bool fvp_reset_plan(const fwl_request *r, uint64_t eptp, const lvp_caps *c, lvp_plan *out) {
    fwl_plan map{};
    if (!r || !c || !out || !fwl_plan_build(r, &map) || r->physical_bits != c->physical_bits || !c->want_wbinvd ||
        c->timer_shift > 20)
        return false;
    const uint64_t root = eptp & ~UINT64_C(4095);
    if ((eptp & 4095) != 0x1e || !root || root > ((UINT64_C(1) << c->physical_bits) - 4096))
        return false;
    const uint64_t cr0 = UINT64_C(0x60000010) | (c->cr0_fixed0 & ~UINT64_C(0x80000001));
    const uint64_t cr4 = bit32(13);
    /* Only NE may differ from architectural reset under this probe profile. */
    if ((cr0 & ~UINT64_C(0x60000030)) || (cr0 & ~c->cr0_fixed1) || (cr4 & c->cr4_fixed0) != c->cr4_fixed0 ||
        (cr4 & ~c->cr4_fixed1))
        return false;
    constexpr uint64_t need = (1ull << 6) | (1ull << 14) | (1ull << 20) | (1ull << 25);
    if ((c->ept & need) != need)
        return false;
    uint32_t pin, pri, sec, en, ex;
    const uint32_t pw = bit32(7) | bit32(9) | bit32(10) | bit32(11) | bit32(12) | bit32(15) | bit32(16) | bit32(19) |
                        bit32(20) | bit32(23) | bit32(24) | bit32(29) | bit32(30) | bit32(31);
    const uint32_t ew = bit32(2) | bit32(14) | bit32(15);
    const uint32_t xw = bit32(2) | bit32(9) | (15u << 18);
    const uint32_t sw = bit32(1) | bit32(6) | bit32(7);
    const bool extended = syle_mach_active_profile()->win_guest_policy;
    uint32_t pin_wanted = 0x49;
    if (extended) {
        /* Virtual-NMI blocking is owned by the guest VMCS until guest IRET. */
        pin_wanted |= static_cast<uint32_t>(c->pin >> 32) & bit32(5);
    }
    if (!ctl(c->pin, pin_wanted, 0x5f | pin_wanted, &pin) || !ctl(c->primary, pw, pw | 0x0401e172u, &pri) ||
        !ctl(c->secondary, sw, sw, &sec) || !ctl(c->entry, ew, ew | 0x11ffu, &en) ||
        !ctl(c->exit, xw, xw | 0x36dffu, &ex))
        return false;
    lvp_plan p{};
#define W(k, v)                   \
    do {                          \
        if (!add(&p, (k), (v)))   \
            return false;         \
    } while (0)
    W(0x4000, pin);
    W(0x4002, pri);
    W(0x401e, sec);
    W(0x4012, en);
    W(0x400c, ex);
    W(0x201a, eptp);
    /* In extended mode, let the guest IDT handle software breakpoints and normal
     * faults from reset; debug-register and #UD exits remain observable. */
    W(0x4004, extended ? (bit32(1) | bit32(6)) : (UINT32_MAX & ~bit32(14)));
    W(0x4006, 0);
    W(0x4008, 0);
    W(0x400a, 0);
    W(0x400e, 0);
    W(0x4010, 0);
    W(0x4014, 0);
    W(0x4016, 0);
    W(0x4018, 0);
    W(0x401a, 0);
    W(0x2010, 0);
    W(0x6000, UINT64_MAX);
    W(0x6002, UINT64_MAX);
    W(0x6004, 0x60000010);
    W(0x6006, 0);
    W(0x2800, UINT64_MAX);
    W(0x2802, 0);
    W(0x2804, UINT64_C(0x0007040600070406));
    W(0x2806, 0);
    for (unsigned i = 0; i < 8; i++) {
        uint64_t sel = 0, ar = 0x93, limit = 0xffff, base = 0;
        if (i == 1) {
            sel = 0xf000;
            ar = 0x9b;
            base = 0xffff0000;
        }
        if (i == 6) {
            ar = 0x10000;
            limit = 0;
        }
        if (i == 7) {
            ar = 0x8b;
        }
        W(0x800 + 2 * i, sel);
        W(0x4800 + 2 * i, limit);
        W(0x4814 + 2 * i, ar);
        W(0x6806 + 2 * i, base);
    }
    W(0x4810, 0xffff);
    W(0x4812, 0xffff);
    W(0x6816, 0);
    W(0x6818, 0);
    W(0x4824, 0);
    W(0x4826, 0);
    W(0x6822, 0);
    W(0x6800, cr0);
    W(0x6802, 0);
    W(0x6804, cr4);
    W(0x681a, 0x400);
    W(0x681c, 0);
    W(0x681e, 0xfff0);
    W(0x6820, 2);
    W(0x482a, 0);
    W(0x6824, 0);
    W(0x6826, 0);
    W(0x482e, UINT64_C(1) << (28 - c->timer_shift));
    p.gpr[3] = 0x600; /* RDX reset processor signature, same family/model as profile. */
    *out = p;
    return true;
#undef W
}
