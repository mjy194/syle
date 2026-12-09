#include "cpu_model.hpp"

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
