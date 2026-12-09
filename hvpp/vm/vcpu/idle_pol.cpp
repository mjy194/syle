#include "idle_pol.hpp"

#include "../../hv/abi/hw_field.h"

namespace syle {

    bool idle_pol::store(hw_wr_fn wr, void *ctx, uint32_t field, uint64_t val) noexcept {
        return wr(ctx, field, val) && !_failed && _busy;
    }

    idle_rc idle_pol::enter_halt(uint64_t rip, uint64_t rflags, uint64_t blocking, hw_wr_fn wr, void *ctx) noexcept {
        if (_busy)
            return fail();
        if (_failed || _halted || _halts == UINT64_MAX || !wr || !flags_ok(rflags) || !(rflags & kRflagsIf) ||
            blocking > 2u || !canonical(rip) || rip == UINT64_MAX || !canonical(rip + 1u))
            return idle_rc::rejected;

        _busy = true;
        if (((rflags & kRflagsRf) && !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), rflags & ~kRflagsRf)) ||
            (blocking && !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY), 0u)) ||
            !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + 1u) ||
            !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_ACTIVITY_STATE), 1u)) {
            return fail();
        }
        _resume_rip = rip + 1u;
        _halt_flags = rflags & ~kRflagsRf;
        _halted = true;
        ++_halts;
        _busy = false;
        return idle_rc::committed;
    }

    idle_rc idle_pol::after_halt(bool proven, bool injected, bool receipt, uint64_t reason, uint64_t rip,
                                 uint64_t rflags, uint64_t blocking, uint64_t activity, uint64_t pending_dbg,
                                 uint64_t dr7, uint64_t entry_info, uint64_t vectoring, uint64_t exit_intr,
                                 hw_wr_fn wr, void *ctx, bool allow_mtf) noexcept {
        if (_busy)
            return fail();
        if (_failed || !_halted)
            return idle_rc::rejected;
        if (!proven || !wr || injected != receipt)
            return fail();

        uint64_t shadow = blocking;
        if (injected)
            shadow &= ~UINT64_C(8);
        if (!flags_ok(rflags) || shadow > 2u || activity > 1u || pending_dbg != 0 || dr7 != 0x400u ||
            entry_info != 0 || vectoring > UINT32_MAX || (vectoring & UINT64_C(0x80000000)) != 0 ||
            exit_intr > UINT32_MAX || (exit_intr & UINT64_C(0x80000000)) != 0)
            return fail();

        if (injected) {
            if (!receipt_reason(reason, allow_mtf) || activity != 0 || _wakeups == UINT64_MAX)
                return fail();
            _halted = false;
            ++_wakeups;
            return idle_rc::committed;
        }
        if ((reason != 52u && reason != 1u) || rip != _resume_rip || rflags != _halt_flags || blocking != 0 ||
            _idle_exits == UINT64_MAX)
            return fail();

        _busy = true;
        if (activity == 0 && !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_ACTIVITY_STATE), 1u))
            return fail();
        ++_idle_exits;
        _busy = false;
        return idle_rc::committed;
    }

    idle_rc idle_pol::retire_pause(uint64_t rflags, uint64_t blocking, uint64_t next_rip, hw_wr_fn wr,
                                   void *ctx) noexcept {
        if (_busy)
            return fail();
        if (_failed || _pauses == UINT64_MAX || !wr || !pause_flags_ok(rflags) || blocking > 2u ||
            (blocking == 1u && !(rflags & kRflagsIf)))
            return idle_rc::rejected;

        _busy = true;
        if (((rflags & kRflagsRf) && !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), rflags & ~kRflagsRf)) ||
            (blocking && !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY), 0u)) ||
            !store(wr, ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), next_rip)) {
            return fail();
        }
        ++_pauses;
        _busy = false;
        return idle_rc::committed;
    }

}  // namespace syle
