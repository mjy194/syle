#include "exc_unit.hpp"

#include "../../hv/abi/hw_field.h"

namespace syle {

    bool exc_unit::write_fields(hw_wr_fn wr, void *ctx, const uint32_t *fields, const uint64_t *values,
                                size_t count) noexcept {
        _busy = true;
        for (size_t i = 0; i < count; ++i) {
            if (!wr(ctx, fields[i], values[i]) || _failed || !_busy) {
                _failed = true;
                _busy = false;
                return false;
            }
        }
        _busy = false;
        return true;
    }

    bool exc_unit::match_fields(hw_rd_fn rd, void *ctx, const uint32_t *fields, const uint64_t *values,
                                size_t count) noexcept {
        _busy = true;
        for (size_t i = 0; i < count; ++i) {
            uint64_t got = 0;
            if (!rd(ctx, fields[i], &got) || _failed || !_busy || got != values[i]) {
                _failed = true;
                _busy = false;
                return false;
            }
        }
        _busy = false;
        return true;
    }

    bool exc_unit::stage_irq(uint8_t vec, hw_wr_fn wr, void *ctx) noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (_failed || _kind != exc_kind::none || !wr || !irq_vector_valid(vec)) {
            _failed = true;
            return false;
        }
        const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
        const uint64_t val = UINT32_C(0x80000000) | vec;
        if (!write_fields(wr, ctx, &field, &val, 1u))
            return false;
        _kind = exc_kind::irq;
        _vector = vec;
        _error_code = 0;
        return true;
    }

    bool exc_unit::stage_nmi(hw_wr_fn wr, void *ctx) noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (_failed || _kind != exc_kind::none || !wr) {
            _failed = true;
            return false;
        }
        const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
        const uint64_t val = kIntrInfoNmi;
        if (!write_fields(wr, ctx, &field, &val, 1u))
            return false;
        _kind = exc_kind::nmi;
        _vector = 2u;
        _error_code = 0;
        return true;
    }

    bool exc_unit::stage_gp(uint64_t rflags, hw_wr_fn wr, void *ctx) noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (_failed || _kind != exc_kind::none || !wr)
            return false;
        const uint32_t fields[4] = {
            syle_hw_field_id(SYLE_HW_GUEST_RFLAGS),
            syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE),
            syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN),
            syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO),
        };
        const uint64_t values[4] = {rflags | kRflagsRf, 0u, 0u, kIntrInfoGp};
        if (!write_fields(wr, ctx, fields, values, 4u))
            return false;
        _kind = exc_kind::gp;
        _vector = 13u;
        _error_code = 0;
        return true;
    }

    bool exc_unit::stage_pf(uint64_t rflags, uint32_t error_code, hw_wr_fn wr, void *ctx) noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (_failed || _kind != exc_kind::none || !wr)
            return false;
        const uint32_t fields[4] = {
            syle_hw_field_id(SYLE_HW_GUEST_RFLAGS),
            syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE),
            syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN),
            syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO),
        };
        const uint64_t values[4] = {rflags | kRflagsRf, error_code, 0u, kIntrInfoPf};
        if (!write_fields(wr, ctx, fields, values, 4u))
            return false;
        _kind = exc_kind::pf;
        _vector = 14u;
        _error_code = error_code;
        return true;
    }

    bool exc_unit::verify_entry(hw_rd_fn rd, void *ctx) noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (_failed)
            return false;
        if (_kind == exc_kind::none)
            return true;
        if (!rd)
            return false;
        if (_kind == exc_kind::irq || _kind == exc_kind::nmi) {
            const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
            const uint64_t expected = (_kind == exc_kind::nmi) ? kIntrInfoNmi : (UINT32_C(0x80000000) | _vector);
            return match_fields(rd, ctx, &field, &expected, 1u);
        }
        const uint32_t fields[3] = {
            syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO),
            syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE),
            syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN),
        };
        const uint64_t expected[3] = {
            (_kind == exc_kind::gp) ? kIntrInfoGp : kIntrInfoPf,
            (_kind == exc_kind::gp) ? 0u : _error_code,
            0u,
        };
        return match_fields(rd, ctx, fields, expected, 3u);
    }

    bool exc_unit::complete(bool proven, uint32_t reason, uint32_t vectoring, uint32_t interruption, hw_wr_fn wr,
                            void *ctx) noexcept {
        if (_busy || _failed || _kind == exc_kind::none || !wr) {
            _failed = true;
            return false;
        }
        if (!proven) {
            _failed = true;
            return false;
        }
        if (_kind == exc_kind::irq || _kind == exc_kind::nmi) {
            if ((reason >> 16) != 0 || (vectoring & UINT32_C(0x80000000)) != 0) {
                _failed = true;
                return false;
            }
            const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
            const uint64_t zero = 0u;
            if (!write_fields(wr, ctx, &field, &zero, 1u))
                return false;
            _kind = exc_kind::none;
            _vector = 0;
            _error_code = 0;
            return true;
        }
        if (_kind == exc_kind::gp && !gp_exit_reason_ok(reason)) {
            _failed = true;
            return false;
        }
        if (((vectoring | interruption) & UINT32_C(0x80000000)) != 0) {
            _failed = true;
            return false;
        }
        const uint32_t fields[3] = {
            syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO),
            syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE),
            syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN),
        };
        const uint64_t zeros[3] = {0u, 0u, 0u};
        if (!write_fields(wr, ctx, fields, zeros, 3u))
            return false;
        _kind = exc_kind::none;
        _vector = 0;
        _error_code = 0;
        return true;
    }

}  // namespace syle
