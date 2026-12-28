#pragma once

namespace vmm {

    // 纯策略多 VM 物理核波次调度引擎（演进自 cpu_pool）。
    // 仅产出调度计划 plan，不直接发送 IPI，不持有任何全局执行锁。
    struct sched final {
        static constexpr unsigned slots = 3;
        static constexpr unsigned capacity = 4;

        struct plan {
            unsigned count{};
            unsigned wave[slots]{};
            unsigned base[slots]{};
            unsigned cores[slots]{};
        };

        // 单 VM 场景下独占宿主核，由其内部调度器按时间片复用超额 vCPU，无需共享池位图。
        [[nodiscard]] static constexpr plan schedule_runtime(unsigned hosts, const unsigned (&width)[slots],
                                                             unsigned runnable, unsigned fixed, unsigned turn,
                                                             const unsigned *pinned_base = nullptr) noexcept {
            if (!width[0] || !hosts)
                return {};
            if (width[1])
                return schedule(hosts, width, runnable, fixed, turn, pinned_base);
            if (width[2] || runnable != 1u || hosts > 128u || width[0] > 128u ||
                (pinned_base && pinned_base[0]))
                return {};
            return {1u, {1u}, {}, {}};
        }

        // 保持平台主 VM 锚定 CPU 0、嵌套 VM 锚定其创建时的 home 核。
        // 其余 VM 分配到最低的不相交物理核区间；若物理核不足则排入后续波次，
        // 并按 turn 轮转冲突波次以保证公平性且不频繁迁移亲和核。
        [[nodiscard]] static constexpr plan schedule(unsigned hosts, const unsigned (&width)[slots],
                                                     unsigned runnable, unsigned fixed, unsigned turn,
                                                     const unsigned *pinned_base = nullptr) noexcept {
            plan result{};
            if (!hosts || hosts > capacity || !runnable || runnable >= (1u << slots))
                return {};
            unsigned home[slots]{};
            unsigned next = 0u;
            for (unsigned i = 0u; i < slots; ++i) {
                if (width[i] > hosts || (!width[i] && (runnable & (1u << i))))
                    return {};
                if (next + width[i] > hosts)
                    next = 0u;
                home[i] = next;
                next += width[i];
            }
            unsigned occupied[slots]{};
            fixed |= 1u;
            const unsigned cohorts[]{runnable & fixed, runnable & ~fixed};
            for (auto set : cohorts) {
                for (unsigned i = 0u; i < slots; ++i) {
                    const auto bit = 1u << i;
                    if (!(set & bit))
                        continue;
                    const auto lanes = (1u << width[i]) - 1u;
                    const bool pinned = (fixed & bit) != 0u;
                    // 调整前序槽位宽度不得迁移已运行的固定（如嵌套）VP。
                    const auto first = pinned ? (pinned_base ? pinned_base[i] : home[i]) : 0u;
                    if (first > hosts - width[i] || (!i && first))
                        return {};
                    const auto last = pinned ? first : hosts - width[i];
                    bool placed = false;
                    for (unsigned w = 0u; !placed && w < slots; ++w) {
                        for (unsigned base = first; base <= last; ++base) {
                            const auto mask = lanes << base;
                            if (occupied[w] & mask)
                                continue;
                            occupied[w] |= mask;
                            result.wave[w] |= bit;
                            result.cores[i] = mask;
                            result.base[i] = base;
                            if (w == result.count)
                                ++result.count;
                            placed = true;
                            break;
                        }
                    }
                    if (!placed)
                        return {};
                }
            }
            if (result.count > 1u) {
                const auto original = result;
                for (unsigned w = 0u; w < result.count; ++w)
                    result.wave[w] = original.wave[(w + turn % result.count) % result.count];
            }
            return result;
        }

        // 校验生成的波次计划是否满足覆盖性、无重叠性与物理核越界约束。
        [[nodiscard]] static constexpr bool valid_plan(const plan &p, unsigned hosts,
                                                       const unsigned (&width)[slots],
                                                       unsigned runnable) noexcept {
            if (!p.count || p.count > slots || !hosts || !runnable || runnable >= (1u << slots))
                return false;
            unsigned seen = 0u;
            for (unsigned w = 0u; w < p.count; ++w) {
                if (!p.wave[w] || (seen & p.wave[w]))
                    return false;
                seen |= p.wave[w];
                unsigned used = 0u;
                for (unsigned i = 0u; i < slots; ++i) {
                    if (!(p.wave[w] & (1u << i)))
                        continue;
                    if (!width[i])
                        return false;
                    if (hosts <= capacity) {
                        if (p.base[i] + width[i] > hosts)
                            return false;
                        const unsigned expected = ((1u << width[i]) - 1u) << p.base[i];
                        if (p.cores[i] != expected || (used & p.cores[i]))
                            return false;
                        used |= p.cores[i];
                    }
                }
            }
            return seen == runnable;
        }
    };

}  // namespace vmm
