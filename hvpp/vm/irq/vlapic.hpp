#ifndef SYLE_VM_IRQ_VLAPIC_HPP
#define SYLE_VM_IRQ_VLAPIC_HPP

#include <cstdint>

namespace syle {

    /* Freestanding C++20 virtual Local APIC (xAPIC register layout + IRR/ISR/TMR/PPR/NMI).
     * Zero heap, zero globals, no host APIC/MSR access. Caller serializes access per vCPU. */
    class vlapic final {
        public:
            using eoi_fn = void (*)(void *ctx, uint32_t cpu_id, uint8_t vec, bool level) noexcept;

            static constexpr uint8_t mode_fixed_edge = 0u;
            static constexpr uint8_t mode_fixed_level = 1u;
            static constexpr uint8_t mode_nmi = 4u;

            static constexpr uint32_t reg_id = 0x020u;
            static constexpr uint32_t reg_ver = 0x030u;
            static constexpr uint32_t reg_tpr = 0x080u;
            static constexpr uint32_t reg_ppr = 0x0a0u;
            static constexpr uint32_t reg_eoi = 0x0b0u;
            static constexpr uint32_t reg_ldr = 0x0d0u;
            static constexpr uint32_t reg_dfr = 0x0e0u;
            static constexpr uint32_t reg_svr = 0x0f0u;
            static constexpr uint32_t reg_isr_base = 0x100u;
            static constexpr uint32_t reg_tmr_base = 0x180u;
            static constexpr uint32_t reg_irr_base = 0x200u;
            static constexpr uint32_t reg_esr = 0x280u;
            static constexpr uint32_t reg_icr_low = 0x300u;
            static constexpr uint32_t reg_icr_high = 0x310u;
            static constexpr uint32_t reg_lvt_timer = 0x320u;
            static constexpr uint32_t reg_lvt_thermal = 0x330u;
            static constexpr uint32_t reg_lvt_perf = 0x340u;
            static constexpr uint32_t reg_lvt_lint0 = 0x350u;
            static constexpr uint32_t reg_lvt_lint1 = 0x360u;
            static constexpr uint32_t reg_lvt_error = 0x370u;
            static constexpr uint32_t reg_timer_icr = 0x380u;
            static constexpr uint32_t reg_timer_ccr = 0x390u;
            static constexpr uint32_t reg_timer_dcr = 0x3e0u;

            vlapic() noexcept = default;
            vlapic(const vlapic &) = delete;
            vlapic &operator=(const vlapic &) = delete;
            vlapic(vlapic &&) = delete;
            vlapic &operator=(vlapic &&) = delete;

            inline void reset(uint32_t apic_id = 0, bool sw_enable = true) noexcept {
                for (unsigned i = 0; i < 4; ++i) {
                    _irr[i] = 0;
                    _aeoi_irr[i] = 0;
                    _isr[i] = 0;
                    _tmr[i] = 0;
                    _pending_level[i] = 0;
                }
                for (unsigned i = 0; i < 6; ++i)
                    _lvt[i] = UINT32_C(0x10000);
                _id = apic_id & 0xffu;
                _tpr = 0;
                _ldr = 0;
                _dfr = UINT32_MAX;
                _svr = sw_enable ? UINT32_C(0x1ff) : UINT32_C(0xff);
                _esr = 0;
                _icr = 0;
                _timer_icr = 0;
                _timer_ccr = 0;
                _timer_dcr = 0;
                _nmi_pending = false;
                _last_eoi_valid = false;
                _last_eoi_level = false;
                _last_eoi_vec = 0;
                _eoi_cb = nullptr;
                _eoi_ctx = nullptr;
            }

            inline void bind_eoi(eoi_fn cb, void *ctx) noexcept {
                _eoi_cb = cb;
                _eoi_ctx = ctx;
            }

            [[nodiscard]] bool rd(uint32_t off, uint64_t &out) const noexcept;
            [[nodiscard]] bool wr(uint32_t off, uint64_t val) noexcept;
            [[nodiscard]] bool can_inject(uint8_t vec, uint8_t mode) const noexcept;
            [[nodiscard]] bool inject(uint8_t vec, uint8_t mode) noexcept;
            [[nodiscard]] bool inject_pic(uint8_t vec, bool auto_eoi) noexcept;
            [[nodiscard]] bool pop_irq(uint8_t &vec) noexcept;
            void eoi() noexcept;

            [[nodiscard]] bool peek_irq(uint8_t &vec) const noexcept;
            [[nodiscard]] uint8_t tpr_threshold() const noexcept;
            [[nodiscard]] bool pop_nmi() noexcept;
            [[nodiscard]] bool eoi_vec(uint8_t &vec, bool &level) noexcept;
            [[nodiscard]] uint8_t ppr() const noexcept;

            [[nodiscard]] uint32_t id() const noexcept { return _id; }
            [[nodiscard]] uint8_t tpr() const noexcept { return _tpr; }
            void set_tpr(uint8_t v) noexcept { _tpr = v; }
            [[nodiscard]] uint32_t svr() const noexcept { return _svr; }
            [[nodiscard]] uint32_t ldr() const noexcept { return _ldr; }
            [[nodiscard]] uint32_t dfr() const noexcept { return _dfr; }
            [[nodiscard]] bool sw_enabled() const noexcept { return (_svr & 0x100u) != 0; }
            [[nodiscard]] bool nmi_pending() const noexcept { return _nmi_pending; }
            [[nodiscard]] uint64_t icr() const noexcept { return _icr; }
            [[nodiscard]] uint32_t lvt_timer() const noexcept { return _lvt[0]; }
            void set_timer_ccr(uint32_t v) noexcept { _timer_ccr = v; }
            [[nodiscard]] bool last_eoi_valid() const noexcept { return _last_eoi_valid; }
            [[nodiscard]] bool last_eoi_level() const noexcept { return _last_eoi_level; }
            [[nodiscard]] uint8_t last_eoi_vec() const noexcept { return _last_eoi_vec; }

        private:
            [[nodiscard]] static int highest_bit(const uint64_t bitmap[4]) noexcept;
            [[nodiscard]] int highest_pending() const noexcept;
            [[nodiscard]] static uint32_t word32(const uint64_t bitmap[4], unsigned idx) noexcept;

            uint64_t _irr[4]{};
            // Keep PIC AEOI separate from ordinary requests sharing a vector.
            uint64_t _aeoi_irr[4]{};
            uint64_t _isr[4]{};
            uint64_t _tmr[4]{};
            uint64_t _pending_level[4]{};
            uint32_t _lvt[6]{UINT32_C(0x10000), UINT32_C(0x10000), UINT32_C(0x10000),
                             UINT32_C(0x10000), UINT32_C(0x10000), UINT32_C(0x10000)};
            uint32_t _id{};
            uint32_t _ldr{};
            uint32_t _dfr{UINT32_MAX};
            uint32_t _svr{UINT32_C(0x1ff)};
            uint32_t _esr{};
            uint64_t _icr{};
            uint32_t _timer_icr{};
            uint32_t _timer_ccr{};
            uint32_t _timer_dcr{};
            eoi_fn _eoi_cb{};
            void *_eoi_ctx{};
            uint8_t _tpr{};
            uint8_t _last_eoi_vec{};
            bool _nmi_pending{};
            bool _last_eoi_valid{};
            bool _last_eoi_level{};
    };

}  // namespace syle

#endif /* SYLE_VM_IRQ_VLAPIC_HPP */
