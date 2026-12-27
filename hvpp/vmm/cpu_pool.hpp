#pragma once

namespace syle {
    // Each runnable VM supplies one bounded SMP round. A round reserves its
    // lanes until join, including halted CPUs that an IPI may wake mid-round.
    struct cpu_pool {
        static constexpr unsigned slots = 3, capacity = 4;
        struct plan {
            unsigned count{}, wave[slots]{}, base[slots]{}, cores[slots]{};
        };

        // A sole VM owns the whole host. Its internal scheduler time-slices
        // excess vCPUs and needs no shared-pool core bitmap.
        static constexpr plan schedule_runtime(unsigned hosts, const unsigned (&width)[slots],
                                               unsigned runnable, unsigned fixed, unsigned turn,
                                               const unsigned *pinned_base = nullptr) noexcept {
            if (!width[0] || !hosts) return {};
            if (width[1]) return schedule(hosts, width, runnable, fixed, turn, pinned_base);
            if (width[2] || runnable != 1 || hosts > 128 || width[0] > 128 ||
                (pinned_base && pinned_base[0])) return {};
            return {1, {1}, {}, {}};
        }

        // Keep the platform owner at CPU 0 and nested CPUs at their home.
        // Place other VMs in the lowest disjoint range. If a VM cannot fit,
        // time-share that range in a later wave. Rotate conflicting waves
        // without changing the chosen affinity on every management call.
        static constexpr plan schedule(unsigned hosts, const unsigned (&width)[slots],
                                       unsigned runnable, unsigned fixed, unsigned turn,
                                       const unsigned *pinned_base = nullptr) noexcept {
            plan result{};
            if (!hosts || hosts > capacity || !runnable || runnable >= (1u << slots)) return {};
            unsigned home[slots]{}, next = 0;
            for (unsigned i = 0; i < slots; ++i) {
                if (width[i] > hosts || (!width[i] && (runnable & (1u << i)))) return {};
                if (next + width[i] > hosts) next = 0;
                home[i] = next;
                next += width[i];
            }
            unsigned occupied[slots]{};
            fixed |= 1u;
            const unsigned cohorts[]{runnable & fixed, runnable & ~fixed};
            for (auto set : cohorts) {
                for (unsigned i = 0; i < slots; ++i) {
                    const auto bit = 1u << i;
                    if (!(set & bit)) continue;
                    const auto lanes = (1u << width[i]) - 1u;
                    const bool pinned = fixed & bit;
                    // Changing an earlier slot's width must never move a live
                    // nested VP. Its home was chosen when it was created.
                    const auto first = pinned ? (pinned_base ? pinned_base[i] : home[i]) : 0u;
                    if (first > hosts - width[i] || (!i && first)) return {};
                    const auto last = pinned ? first : hosts - width[i];
                    bool placed = false;
                    for (unsigned w = 0; !placed && w < slots; ++w) {
                        for (unsigned base = first; base <= last; ++base) {
                            const auto mask = lanes << base;
                            if (occupied[w] & mask) continue;
                            occupied[w] |= mask;
                            result.wave[w] |= bit;
                            result.cores[i] = mask;
                            result.base[i] = base;
                            if (w == result.count) ++result.count;
                            placed = true;
                            break;
                        }
                    }
                    if (!placed) return {};
                }
            }
            if (result.count > 1) {
                const auto original = result;
                for (unsigned w = 0; w < result.count; ++w)
                    result.wave[w] = original.wave[(w + turn % result.count) % result.count];
            }
            return result;
        }
    };
}
