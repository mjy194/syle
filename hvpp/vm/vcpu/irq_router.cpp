#include "irq_router.hpp"

namespace syle {

    int irq_router::highest_bit(const uint64_t bitmap[4]) noexcept {
        for (int word = 3; word >= 0; --word) {
            if (bitmap[word] != 0u)
                return word * 64 + (63 - __builtin_clzll(bitmap[word]));
        }
        return -1;
    }

    void irq_router::reset() noexcept {
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return;
        }
        for (int i = 0; i < 4; ++i) {
            _irr[i] = 0;
            _isr[i] = 0;
        }
        _tpr = 0;
        _nmi_pending = false;
        _tx.reset();
    }

    bool irq_router::raise_vector(uint32_t owner_cpu, uint8_t vector) noexcept {
        if (_tx.is_failed() || vector < 16u)
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;
        _irr[vector >> 6] |= (UINT64_C(1) << (vector & 63u));
        guard.commit();
        return true;
    }

    bool irq_router::raise_nmi(uint32_t owner_cpu) noexcept {
        if (_tx.is_failed())
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;
        _nmi_pending = true;
        guard.commit();
        return true;
    }

    bool irq_router::set_tpr(uint32_t owner_cpu, uint8_t tpr) noexcept {
        if (_tx.is_failed())
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;
        _tpr = tpr;
        guard.commit();
        return true;
    }

    bool irq_router::eoi(uint32_t owner_cpu) noexcept {
        if (_tx.is_failed())
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;
        const int top = highest_bit(_isr);
        if (top >= 0)
            _isr[top >> 6] &= ~(UINT64_C(1) << (top & 63u));
        guard.commit();
        return true;
    }

    irq_decision irq_router::poll(uint32_t, bool interrupts_enabled, bool in_shadow, bool nmi_blocked) const noexcept {
        if (_tx.is_failed())
            return {};
        if (_nmi_pending && !nmi_blocked)
            return {irq_delivery_kind::nmi, 2u};
        const int vec = highest_bit(_irr);
        if (vec < 16)
            return {};
        const int isr_top = highest_bit(_isr);
        const int isr_cls = (isr_top >= 0) ? (isr_top >> 4) : 0;
        const uint8_t ppr_class = static_cast<uint8_t>(((_tpr >> 4) > isr_cls) ? (_tpr >> 4) : isr_cls);
        if (static_cast<uint8_t>(vec >> 4) <= ppr_class)
            return {};
        if (!interrupts_enabled || in_shadow)
            return {irq_delivery_kind::need_window, static_cast<uint8_t>(vec)};
        return {irq_delivery_kind::external_vector, static_cast<uint8_t>(vec)};
    }

    bool irq_router::accept(uint32_t owner_cpu, const irq_decision &decision) noexcept {
        if (_tx.is_failed())
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;
        if (decision.kind == irq_delivery_kind::nmi) {
            if (!_nmi_pending)
                return false;
            _nmi_pending = false;
            guard.commit();
            return true;
        }
        if (decision.kind == irq_delivery_kind::external_vector) {
            const uint8_t v = decision.vector;
            const uint64_t bit = UINT64_C(1) << (v & 63u);
            if (!(_irr[v >> 6] & bit))
                return false;
            _irr[v >> 6] &= ~bit;
            _isr[v >> 6] |= bit;
            guard.commit();
            return true;
        }
        return false;
    }

}  // namespace syle
