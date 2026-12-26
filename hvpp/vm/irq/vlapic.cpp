#include "vlapic.hpp"

namespace syle {

    int vlapic::highest_bit(const uint64_t bitmap[4]) noexcept {
        for (int word = 3; word >= 0; --word) {
            if (bitmap[word] != 0u)
                return word * 64 + (63 - __builtin_clzll(bitmap[word]));
        }
        return -1;
    }

    uint32_t vlapic::word32(const uint64_t bitmap[4], unsigned idx) noexcept {
        const uint64_t w = bitmap[idx >> 1];
        return static_cast<uint32_t>((idx & 1u) ? (w >> 32) : (w & UINT32_MAX));
    }

    uint8_t vlapic::ppr() const noexcept {
        const int top_isr = highest_bit(_isr);
        const uint8_t isr_cls = (top_isr >= 0) ? static_cast<uint8_t>(top_isr >> 4) : 0u;
        const uint8_t tpr_cls = static_cast<uint8_t>(_tpr >> 4);
        if (tpr_cls >= isr_cls)
            return _tpr;
        return static_cast<uint8_t>(isr_cls << 4);
    }

    bool vlapic::rd(uint32_t off, uint64_t &out) const noexcept {
        if ((off & 0xfu) != 0u)
            return false;
        if (off >= reg_isr_base && off < reg_isr_base + 0x80u) {
            out = word32(_isr, (off - reg_isr_base) >> 4);
            return true;
        }
        if (off >= reg_tmr_base && off < reg_tmr_base + 0x80u) {
            out = word32(_tmr, (off - reg_tmr_base) >> 4);
            return true;
        }
        if (off >= reg_irr_base && off < reg_irr_base + 0x80u) {
            const unsigned index = (off - reg_irr_base) >> 4;
            out = word32(_irr, index) | word32(_aeoi_irr, index);
            return true;
        }
        switch (off) {
            case reg_id:
                out = static_cast<uint64_t>(_id) << 24;
                return true;
            case reg_ver:
                out = UINT64_C(0x00050014);
                return true;
            case reg_tpr:
                out = _tpr;
                return true;
            case reg_ppr:
                out = ppr();
                return true;
            case reg_ldr:
                out = _ldr;
                return true;
            case reg_dfr:
                out = _dfr;
                return true;
            case reg_svr:
                out = _svr;
                return true;
            case reg_esr:
                out = _esr;
                return true;
            case reg_icr_low:
                out = _icr & UINT32_MAX;
                return true;
            case reg_icr_high:
                out = _icr >> 32;
                return true;
            case reg_lvt_timer:
            case reg_lvt_thermal:
            case reg_lvt_perf:
            case reg_lvt_lint0:
            case reg_lvt_lint1:
            case reg_lvt_error:
                out = _lvt[(off - reg_lvt_timer) >> 4];
                return true;
            case reg_timer_icr:
                out = _timer_icr;
                return true;
            case reg_timer_ccr:
                out = _timer_ccr;
                return true;
            case reg_timer_dcr:
                out = _timer_dcr;
                return true;
            default:
                return false;
        }
    }

    bool vlapic::wr(uint32_t off, uint64_t val) noexcept {
        if ((off & 0xfu) != 0u || (val >> 32) != 0u)
            return false;
        const uint32_t v = static_cast<uint32_t>(val);
        switch (off) {
            case reg_tpr:
                if (v > 0xffu)
                    return false;
                _tpr = static_cast<uint8_t>(v);
                return true;
            case reg_eoi:
                if (v != 0u)
                    return false;
                eoi();
                return true;
            case reg_ldr:
                _ldr = v & UINT32_C(0xff000000);
                return true;
            case reg_dfr:
                _dfr = v | UINT32_C(0x0fffffff);
                return true;
            case reg_svr:
                if (v & ~UINT32_C(0x1ff))
                    return false;
                _svr = v;
                if (!(_svr & 0x100u)) {
                    for (unsigned i = 0; i < 6; ++i)
                        _lvt[i] |= UINT32_C(0x10000);
                }
                return true;
            case reg_esr:
                _esr = 0;
                return true;
            case reg_icr_low:
                _icr = (_icr & UINT64_C(0xffffffff00000000)) | v;
                return true;
            case reg_icr_high:
                _icr = (_icr & UINT64_C(0x00000000ffffffff)) | (static_cast<uint64_t>(v) << 32);
                return true;
            case reg_lvt_timer:
                if (v & ~UINT32_C(0x300ff))
                    return false;
                _lvt[0] = v;
                return true;
            case reg_lvt_thermal:
            case reg_lvt_perf:
            case reg_lvt_lint0:
            case reg_lvt_lint1:
            case reg_lvt_error:
                _lvt[(off - reg_lvt_timer) >> 4] = v;
                return true;
            case reg_timer_icr:
                _timer_icr = v;
                return true;
            case reg_timer_dcr:
                if (v & ~UINT32_C(0xb))
                    return false;
                _timer_dcr = v;
                return true;
            default:
                return false;
        }
    }

    bool vlapic::can_inject(uint8_t vec, uint8_t mode) const noexcept {
        if (mode == mode_nmi)
            return true;
        if (mode != mode_fixed_edge && mode != mode_fixed_level)
            return false;
        if (vec < 16u || !sw_enabled())
            return false;
        const unsigned word = vec >> 6;
        const uint64_t bit = UINT64_C(1) << (vec & 63u);
        const bool level = (mode == mode_fixed_level);
        if ((_irr[word] & bit) && (((_pending_level[word] & bit) != 0u) != level))
            return false;
        if ((_isr[word] & bit) && (((_tmr[word] & bit) != 0u) != level))
            return false;
        return true;
    }

    bool vlapic::inject(uint8_t vec, uint8_t mode) noexcept {
        if (!can_inject(vec, mode))
            return false;
        if (mode == mode_nmi) {
            _nmi_pending = true;
            return true;
        }
        const unsigned word = vec >> 6;
        const uint64_t bit = UINT64_C(1) << (vec & 63u);
        const bool level = (mode == mode_fixed_level);
        _irr[word] |= bit;
        if (level)
            _pending_level[word] |= bit;
        else
            _pending_level[word] &= ~bit;
        return true;
    }

    bool vlapic::inject_pic(uint8_t vec, bool auto_eoi) noexcept {
        if (!auto_eoi) return inject(vec, mode_fixed_edge);
        if (vec < 16u || !sw_enabled()) return false;
        _aeoi_irr[vec >> 6] |= UINT64_C(1) << (vec & 63u);
        return true;
    }

    int vlapic::highest_pending() const noexcept {
        for (int word = 3; word >= 0; --word) {
            const auto pending = _irr[word] | _aeoi_irr[word];
            if (pending) return word * 64 + (63 - __builtin_clzll(pending));
        }
        return -1;
    }

    bool vlapic::peek_irq(uint8_t &vec) const noexcept {
        if (!sw_enabled())
            return false;
        const int top = highest_pending();
        if (top < 16)
            return false;
        const uint8_t ppr_cls = static_cast<uint8_t>(ppr() >> 4);
        if (static_cast<uint8_t>(top >> 4) <= ppr_cls)
            return false;
        vec = static_cast<uint8_t>(top);
        return true;
    }

    uint8_t vlapic::tpr_threshold() const noexcept {
        if (!sw_enabled())
            return 0u;
        const int top = highest_pending();
        if (top < 16)
            return 0u;
        const int isr_top = highest_bit(_isr);
        const uint8_t isr_cls = (isr_top >= 16) ? static_cast<uint8_t>(isr_top >> 4) : 0u;
        const uint8_t vec_cls = static_cast<uint8_t>(top >> 4);
        if (vec_cls <= isr_cls)
            return 0u;
        const uint8_t tpr_cls = static_cast<uint8_t>(_tpr >> 4);
        return (vec_cls <= tpr_cls) ? vec_cls : 0u;
    }

    bool vlapic::pop_irq(uint8_t &vec) noexcept {
        uint8_t selected = 0;
        if (!peek_irq(selected))
            return false;
        const unsigned word = selected >> 6;
        const uint64_t bit = UINT64_C(1) << (selected & 63u);
        // An ordinary request at this vector takes precedence and still needs
        // its own EOI. PIC AEOI completes on acceptance without entering ISR.
        if (!(_irr[word] & bit)) {
            _aeoi_irr[word] &= ~bit;
            vec = selected;
            return true;
        }
        _irr[word] &= ~bit;
        _isr[word] |= bit;
        if (_pending_level[word] & bit) {
            _tmr[word] |= bit;
            _pending_level[word] &= ~bit;
        } else {
            _tmr[word] &= ~bit;
        }
        vec = selected;
        return true;
    }

    bool vlapic::pop_nmi() noexcept {
        if (!_nmi_pending)
            return false;
        _nmi_pending = false;
        return true;
    }

    bool vlapic::eoi_vec(uint8_t &vec, bool &level) noexcept {
        const int top = highest_bit(_isr);
        if (top < 0) {
            _last_eoi_valid = false;
            _last_eoi_level = false;
            _last_eoi_vec = 0;
            return false;
        }
        const unsigned word = static_cast<unsigned>(top) >> 6;
        const uint64_t bit = UINT64_C(1) << (static_cast<unsigned>(top) & 63u);
        const bool was_level = (_tmr[word] & bit) != 0u;
        _isr[word] &= ~bit;
        _tmr[word] &= ~bit;
        _last_eoi_valid = true;
        _last_eoi_level = was_level;
        _last_eoi_vec = static_cast<uint8_t>(top);
        vec = _last_eoi_vec;
        level = _last_eoi_level;
        if (_eoi_cb)
            _eoi_cb(_eoi_ctx, _id, _last_eoi_vec, _last_eoi_level);
        return true;
    }

    void vlapic::eoi() noexcept {
        uint8_t vec = 0;
        bool level = false;
        (void)eoi_vec(vec, level);
    }

}  // namespace syle
