#ifndef SYLE_VM_IRQ_VIRQ_HPP
#define SYLE_VM_IRQ_VIRQ_HPP

#include <cstdint>

#include "../../../include/syle/guest_control.h"
#include "vlapic.hpp"
#include "vtimer.hpp"

namespace syle {

    struct ipi_req {
            uint32_t dst{0};
            uint8_t vec{0};
            uint8_t mode{0};
            bool broadcast{false};
    };

    struct gsi_route {
            uint32_t dst_cpu{0};
            uint8_t vec{0};
            bool level{false};
            bool masked{true};
            bool asserted{false};
            bool remote_irr{false};
    };

    /* Consolidated VM-level virtual interrupt controller: owns per-vCPU vlapic + vtimer
     * with exact sparse vCPU membership tracking and IOAPIC-style GSI routing. */
    class virq final {
        public:
            static constexpr uint32_t max_cpus = SYLE_GUEST_MAX_VCPUS;
            static constexpr uint32_t max_gsis = 24u;
            static_assert(max_cpus <= 128u, "virq cpu bitmap covers up to 128 vCPUs");

            virq() noexcept = default;
            virq(const virq &) = delete;
            virq &operator=(const virq &) = delete;
            virq(virq &&) = delete;
            virq &operator=(virq &&) = delete;

            [[nodiscard]] inline bool has_cpu(uint32_t cpu_id) const noexcept {
                return cpu_id < max_cpus &&
                       ((_cpu_mask[cpu_id >> 6] & (UINT64_C(1) << (cpu_id & 63u))) != 0u);
            }

            inline void reset(uint32_t initial_cpus = 0u) noexcept {
                const uint32_t n = (initial_cpus > max_cpus) ? max_cpus : initial_cpus;
                for (uint32_t i = 0; i < max_cpus; ++i) {
                    if (has_cpu(i) || i < n) {
                        _lapics[i].reset(i, true);
                        _timers[i].reset(0);
                    }
                }
                _cpu_mask[0] = 0;
                _cpu_mask[1] = 0;
                for (uint32_t i = 0; i < n; ++i)
                    _cpu_mask[i >> 6] |= (UINT64_C(1) << (i & 63u));
                for (uint32_t i = 0; i < max_gsis; ++i)
                    _gsis[i] = {};
            }

            inline void clear_state() noexcept {
                for (uint32_t i = 0; i < max_cpus; ++i) {
                    if (has_cpu(i)) {
                        _lapics[i].reset(i, true);
                        _timers[i].reset(0);
                    }
                }
                for (uint32_t i = 0; i < max_gsis; ++i)
                    _gsis[i] = {};
            }

            inline void admit_cpu(uint32_t cpu_id) noexcept {
                if (cpu_id >= max_cpus || has_cpu(cpu_id))
                    return;
                _lapics[cpu_id].reset(cpu_id, true);
                _timers[cpu_id].reset(0);
                _cpu_mask[cpu_id >> 6] |= (UINT64_C(1) << (cpu_id & 63u));
            }

            inline void remove_cpu(uint32_t cpu_id) noexcept {
                if (!has_cpu(cpu_id))
                    return;
                _cpu_mask[cpu_id >> 6] &= ~(UINT64_C(1) << (cpu_id & 63u));
                _lapics[cpu_id].reset(cpu_id, true);
                _timers[cpu_id].reset(0);
                for (uint32_t i = 0; i < max_gsis; ++i) {
                    if (_gsis[i].dst_cpu == cpu_id) {
                        _gsis[i].remote_irr = false;
                        _gsis[i].masked = true;
                    }
                }
            }

            void set_gsi(uint32_t gsi, bool lvl) noexcept;
            [[nodiscard]] bool send_ipi(uint32_t src, const ipi_req &req) noexcept;
            [[nodiscard]] bool next_irq(uint32_t cpu_id, uint8_t &vec) noexcept;
            [[nodiscard]] bool has_pending(uint32_t cpu_id) const noexcept {
                uint8_t vec = 0;
                return has_cpu(cpu_id) && _lapics[cpu_id].peek_irq(vec);
            }

            [[nodiscard]] bool configure_gsi(uint32_t gsi, uint8_t vec, uint32_t dst_cpu, bool level,
                                             bool masked = false) noexcept;
            void eoi(uint32_t cpu_id) noexcept;
            [[nodiscard]] bool poll_timer(uint32_t cpu_id, uint64_t now_ns) noexcept;

            [[nodiscard]] inline uint32_t cpu_count() const noexcept {
                return popcount64(_cpu_mask[0]) + popcount64(_cpu_mask[1]);
            }
            [[nodiscard]] vlapic *lapic(uint32_t cpu_id) noexcept {
                return has_cpu(cpu_id) ? &_lapics[cpu_id] : nullptr;
            }
            [[nodiscard]] const vlapic *lapic(uint32_t cpu_id) const noexcept {
                return has_cpu(cpu_id) ? &_lapics[cpu_id] : nullptr;
            }
            [[nodiscard]] vtimer *timer(uint32_t cpu_id) noexcept {
                return has_cpu(cpu_id) ? &_timers[cpu_id] : nullptr;
            }
            [[nodiscard]] const vtimer *timer(uint32_t cpu_id) const noexcept {
                return has_cpu(cpu_id) ? &_timers[cpu_id] : nullptr;
            }
            [[nodiscard]] const gsi_route *gsi(uint32_t idx) const noexcept {
                return idx < max_gsis ? &_gsis[idx] : nullptr;
            }

        private:
            static constexpr uint32_t popcount64(uint64_t x) noexcept {
                x = x - ((x >> 1) & UINT64_C(0x5555555555555555));
                x = (x & UINT64_C(0x3333333333333333)) + ((x >> 2) & UINT64_C(0x3333333333333333));
                x = (x + (x >> 4)) & UINT64_C(0x0f0f0f0f0f0f0f0f);
                return static_cast<uint32_t>((x * UINT64_C(0x0101010101010101)) >> 56);
            }

            static void handle_lapic_eoi(void *ctx, uint32_t cpu_id, uint8_t vec, bool level) noexcept;
            void propagate_level_eoi(uint32_t cpu_id, uint8_t vec) noexcept;

            uint64_t _cpu_mask[2]{};
            gsi_route _gsis[max_gsis]{};
            vlapic _lapics[max_cpus]{};
            vtimer _timers[max_cpus]{};
    };

}  // namespace syle

#endif /* SYLE_VM_IRQ_VIRQ_HPP */
