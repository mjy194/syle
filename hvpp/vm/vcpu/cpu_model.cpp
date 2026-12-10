#include "cpu_model.hpp"
#include "../../../hv/firmware_cpu_profile.h"
#include "../../../hv/firmware_active_cpu.h"
#include "../../../hv/firmware_active_cpu_de.h"
#include "../../../hv/firmware_active_cpu_tsc.h"
#include "../../../hv/firmware_boot_invlpg.h"

namespace syle {

    bool cpu_model::cr_valid(const cr_state &s, uint64_t ram_limit, ram_check_fn ram_ok) const noexcept {
        if (ram_limit < 4096u || (ram_limit & 4095u) != 0 || ram_limit > UINT64_C(0xc0000000))
            return false;
        if (!cr0_ok(s.cr0) || !cr4_ok(s.cr4) || !efer_ok(s.efer) || (s.cr3 & 4095u) != 0)
            return false;
        const bool cr3_bad = _cfg.allow_high_ram ? (!ram_ok || !ram_ok(s.cr3, 4096u)) : (s.cr3 > ram_limit - 4096u);
        if (cr3_bad)
            return false;
        if ((s.cr0 & kCr0Pg) && !(s.cr0 & kCr0Pe))
            return false;
        if ((s.cr0 & kCr0Nw) && !(s.cr0 & kCr0Cd))
            return false;
        const bool lm = (s.cr0 & kCr0Pg) != 0 && (s.efer & kEferLme) != 0;
        return (!lm || (s.cr4 & kCr4Pae) != 0) && s.ia32e == lm && ((s.efer & kEferLma) != 0) == lm;
    }

    bool cpu_model::write_cr(const cr_state &cur, uint64_t ram_limit, cr_reg reg, uint64_t val, cr_state &out,
                             ram_check_fn ram_ok) const noexcept {
        if (!cr_valid(cur, ram_limit, ram_ok))
            return false;
        cr_state next = cur;
        switch (reg) {
            case cr_reg::cr0:
                if (cur.ia32e && !(val & kCr0Pg))
                    return false;
                // Intel SDM MOV to CR0: ET (bit 4) is hardwired to 1; clearing is ignored.
                next.cr0 = val | kCr0Et;
                break;
            case cr_reg::cr3:
                next.cr3 = val;
                break;
            case cr_reg::cr4:
                next.cr4 = val;
                break;
            case cr_reg::efer:
                if ((val & kEferLma) != (cur.efer & kEferLma))
                    return false;
                if ((cur.cr0 & kCr0Pg) && ((val ^ cur.efer) & kEferLme))
                    return false;
                next.efer = val;
                break;
            default:
                return false;
        }
        next.ia32e = (next.cr0 & kCr0Pg) != 0 && (next.efer & kEferLme) != 0;
        next.efer = (next.efer & ~kEferLma) | (next.ia32e ? kEferLma : 0);
        if (!cr_valid(next, ram_limit, ram_ok))
            return false;
        out = next;
        return true;
    }

}  // namespace syle


// --- Firmware CPU profile / active-CPU / boot-INVLPG C bridges ---
namespace {

constexpr syle::cpu_model kBaseModel{syle::cpu_model_cfg::firmware_base()};
constexpr syle::cpu_model kApicModel{syle::cpu_model_cfg::firmware_apic()};
constexpr syle::cpu_model kApicDeModel{syle::cpu_model_cfg::firmware_apic_de()};
constexpr syle::cpu_model kApicDeTscModel{syle::cpu_model_cfg::firmware_apic_de_tsc()};

syle::host_caps to_caps(const fcp_host *h) noexcept {
    return {
        h->max_basic,
        h->max_extended,
        h->basic_edx,
        h->extended_edx,
        static_cast<uint8_t>(h->physical_bits > 255u ? 255u : h->physical_bits),
        static_cast<uint8_t>(h->virtual_bits > 255u ? 255u : h->virtual_bits),
    };
}

bool query_model(const syle::cpu_model &m, const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) noexcept {
    if (!out || !h)
        return false;
    syle::cpuid_leaf r{};
    if (!m.cpuid(to_caps(h), leaf, sub, r))
        return false;
    *out = {r.eax, r.ebx, r.ecx, r.edx};
    return true;
}

}  // namespace

bool fcp_efer_allowed(uint64_t v) { return kBaseModel.efer_ok(v); }
bool fcp_supported(const fcp_host *h) { return h && kBaseModel.supported(to_caps(h)); }
bool fcp_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    return query_model(kBaseModel, h, leaf, sub, out);
}

bool fca_supported(const fcp_host *h) { return h && kApicModel.supported(to_caps(h)); }
bool fca_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    return query_model(kApicModel, h, leaf, sub, out);
}

bool fcad_supported(const fcp_host *h) { return h && kApicDeModel.supported(to_caps(h)); }
bool fcad_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    return query_model(kApicDeModel, h, leaf, sub, out);
}

bool fcats_supported(const fcp_host *h) { return h && kApicDeTscModel.supported(to_caps(h)); }
bool fcats_query(const fcp_host *h, bool source, uint32_t leaf, uint32_t sub, fcp_result *out) {
    return source && query_model(kApicDeTscModel, h, leaf, sub, out);
}

bool fbinv_decode(const uint8_t *b, size_t n, unsigned len, const uint64_t regs[16], uint64_t linear) {
    if (!b || !regs || n < len || ((linear >> 47) != 0 && (linear >> 47) != 0x1ffffu))
        return false;
    unsigned at = 0, rex = 0;
    if (len == 4) {
        rex = b[at++];
        if ((rex & 0xf0u) != 0x40u || (rex & 6u))
            return false;
    } else if (len != 3) {
        return false;
    }
    if (b[at++] != 0x0f || b[at++] != 1)
        return false;
    const uint8_t mod = b[at];
    const unsigned base = (mod & 7u) + ((rex & 1u) ? 8u : 0u);
    if ((mod & 0xf8u) != 0x38u || (mod & 7u) == 4u || (mod & 7u) == 5u)
        return false;
    return regs[base] == linear;
}
