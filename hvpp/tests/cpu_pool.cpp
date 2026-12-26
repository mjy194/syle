#include "../vmm/cpu_pool.hpp"
#include <cassert>
#include <cstdio>

int main() {
    using syle::cpu_pool;
    unsigned checked = 0;
    for (unsigned hosts = 2; hosts <= 4; ++hosts)
    for (unsigned a = 1; a <= hosts; ++a)
    for (unsigned b = 1; b <= hosts; ++b)
    for (unsigned c = 0; c <= hosts; ++c)
    for (unsigned fixed = 0; fixed < 8; ++fixed)
    for (unsigned mask = 1; mask < 8; ++mask) {
        const unsigned width[]{a,b,c};
        const auto first = cpu_pool::schedule(hosts, width, mask, fixed, 0);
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
    const unsigned wide[]{4,2,1};
    assert(!cpu_pool::schedule(2, wide, 7, 0, 0).count);
    assert(!cpu_pool::schedule(4, wide, 8, 0, 0).count);
    assert(!cpu_pool::schedule(4, wide, 0, 0, 0).count);
    std::printf("CPU pool: %u affinity, exclusion and bounded service cases PASS\n", checked);
}
