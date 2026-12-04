#ifndef SYLE_VM_VCPU_IRQ_ROUTER_HPP
#define SYLE_VM_VCPU_IRQ_ROUTER_HPP

#include <cstdint>

#include "../../support/atomic_tx_guard.hpp"

namespace syle {

    enum class irq_delivery_kind : uint8_t {
        none = 0,
        external_vector,
        nmi,
        need_window
    };

    struct irq_decision {
            irq_delivery_kind kind{irq_delivery_kind::none};
            uint8_t vector{};
    };

    /* Consolidated freestanding C++20 per-vCPU interrupt router:
     * unifies NMI priority, 256-bit IRR/ISR tracking, CR8/TPR priority class gating,
     * EOI retirement, and interrupt-window admission. */
    class irq_router final {
        public:
            irq_router() noexcept = default;
            irq_router(const irq_router &) = delete;
            irq_router &operator=(const irq_router &) = delete;
            irq_router(irq_router &&) = delete;
            irq_router &operator=(irq_router &&) = delete;

            void reset() noexcept;

            [[nodiscard]] bool raise_vector(uint32_t owner_cpu, uint8_t vector) noexcept;
            [[nodiscard]] bool raise_nmi(uint32_t owner_cpu) noexcept;
            [[nodiscard]] bool set_tpr(uint32_t owner_cpu, uint8_t tpr) noexcept;
            [[nodiscard]] bool eoi(uint32_t owner_cpu) noexcept;

            [[nodiscard]] irq_decision poll(uint32_t owner_cpu, bool interrupts_enabled, bool in_shadow,
                                            bool nmi_blocked) const noexcept;
            [[nodiscard]] bool accept(uint32_t owner_cpu, const irq_decision &decision) noexcept;

            [[nodiscard]] uint8_t tpr() const noexcept { return _tpr; }
            [[nodiscard]] bool nmi_pending() const noexcept { return _nmi_pending; }
            [[nodiscard]] bool failed() const noexcept { return _tx.is_failed(); }

        private:
            [[nodiscard]] static int highest_bit(const uint64_t bitmap[4]) noexcept;

            detail::atomic_tx_state _tx{};
            uint64_t _irr[4]{};
            uint64_t _isr[4]{};
            uint8_t _tpr{};
            bool _nmi_pending{};
    };

}  // namespace syle
#endif /* SYLE_VM_VCPU_IRQ_ROUTER_HPP */
