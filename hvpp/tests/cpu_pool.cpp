#include "../vmm/cpu_pool.hpp"
#include <cassert>
#include <cstdio>

int main() {
    using syle::cpu_pool;
    constexpr unsigned single[]{128,0,0}, invalid[]{129,0,0}, gap[]{1,0,1};
    static_assert(cpu_pool::schedule_runtime(1, single, 1, 0, 0).wave[0] == 1);
    static_assert(cpu_pool::schedule_runtime(128, single, 1, 0, 0).count == 1);
    static_assert(!cpu_pool::schedule_runtime(0, single, 1, 0, 0).count);
    static_assert(!cpu_pool::schedule_runtime(1, single, 3, 0, 0).count);
    static_assert(!cpu_pool::schedule_runtime(1, invalid, 1, 0, 0).count);
    static_assert(!cpu_pool::schedule_runtime(1, gap, 1, 0, 0).count);
    unsigned checked = 0;
    for (unsigned hosts = 1; hosts <= 4; ++hosts)
    for (unsigned a = 1; a <= hosts; ++a)
    for (unsigned b = 1; b <= hosts; ++b)
    for (unsigned c = 0; c <= hosts; ++c)
    for (unsigned fixed = 0; fixed < 8; ++fixed)
    for (unsigned mask = 1; mask < 8; ++mask) {
        const unsigned width[]{a,b,c};
        const auto first = cpu_pool::schedule_runtime(hosts, width, mask, fixed, 0);
        if (!c && (mask & 4u)) { assert(!first.count); continue; }
        assert(first.count && first.count <= 3);
        unsigned leaders = 0;
        for (unsigned turn = 0; turn < first.count; ++turn) {
            auto p = cpu_pool::schedule(hosts, width, mask, fixed, turn);
            assert(p.count == first.count);
            leaders |= p.wave[0];
            unsigned seen = 0;
            for (unsigned w = 0; w < p.count; ++w) {
                assert(p.wave[w] && !(seen & p.wave[w]));
                seen |= p.wave[w];
                unsigned used = 0;
                for (unsigned i = 0; i < 3; ++i) {
                    if (!(p.wave[w] & (1u << i))) continue;
                    assert(p.base[i] == first.base[i] && p.base[i] + width[i] <= hosts);
                    assert(p.cores[i] == ((1u << width[i]) - 1u) << p.base[i]);
                    assert(!(used & p.cores[i]));
                    used |= p.cores[i];
                    if ((fixed | 1u) & (1u << i))
                        assert(cpu_pool::schedule(hosts, width, 1u << i, fixed, turn).base[i] == p.base[i]);
                }
            }
            assert(seen == mask);
        }
        assert(leaders == mask);
        ++checked;
    }
    // C was started on CPU 2 when A and B each requested one CPU. Replacing
    // A with a three-CPU VM must move C to another wave, never another CPU.
    const unsigned resized[]{3,1,1};
    const unsigned homes[]{0,1,2};
    const auto retained = cpu_pool::schedule(4, resized, 7, 4, 0, homes);
    assert(retained.count == 2 && retained.base[2] == 2 && retained.base[0] == 0);
    assert(retained.wave[0] == 3 && retained.wave[1] == 4);
    const unsigned bad_home[]{0,1,4};
    assert(!cpu_pool::schedule(4, resized, 7, 4, 0, bad_home).count);
    const unsigned wide[]{4,2,1};
    assert(!cpu_pool::schedule(2, wide, 7, 0, 0).count);
    assert(!cpu_pool::schedule(4, wide, 8, 0, 0).count);
    assert(!cpu_pool::schedule(4, wide, 0, 0, 0).count);
    std::printf("CPU pool: %u affinity, exclusion and bounded service cases PASS\n", checked);
}
