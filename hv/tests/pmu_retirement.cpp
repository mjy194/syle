#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include <cassert>
#include <cstdio>

struct writes {
    unsigned count{}, fail{};
    uint32_t fields[2]{};
    uint64_t values[2]{};
    static bool put(void *raw, uint32_t field, uint64_t value) {
        auto &s = *static_cast<writes *>(raw);
        assert(s.count < 2);
        s.fields[s.count] = field;
        s.values[s.count++] = value;
        return s.count != s.fail;
    }
};

int main() {
    guest_pmu pmu{};
    pmu.counter[0] = UINT64_C(0x123456789a);
    for (unsigned fail = 0; fail < 3; ++fail) {
        uint64_t gpr[15]{};
        writes w{};
        w.fail = fail;
        const auto result = gpm_retire_rdpmc(&pmu, true, gpr, 0, 0, 0x1000, 2, 0x10202, true, &w, writes::put);
        assert(result == (fail ? GPM_INSTRUCTION_REJECTED : GPM_INSTRUCTION_COMMITTED));
        assert(gpr[0] == 0x3456789a && gpr[3] == 0x12);
        assert(w.count == (fail == 1 ? 1u : 2u));
        assert(w.fields[0] == 0x6820 && w.values[0] == 0x202);
        if (w.count == 2)
            assert(w.fields[1] == 0x681e && w.values[1] == 0x1002);
    }
    uint64_t gpr[15]{};
    writes w{};
    assert(gpm_retire_rdpmc(&pmu, true, gpr, 0, 0, 0x1000, 3, 0, false, &w, writes::put) == GPM_INSTRUCTION_REJECTED);
    assert(!w.count);
    assert(gpm_retire_rdpmc(&pmu, true, gpr, 3, 0, 0x1000, 2, 0, false, &w, writes::put) == GPM_INSTRUCTION_GP);
    assert(!w.count && !gpr[0]);
    assert(gpm_retire_rdpmc(&pmu, false, gpr, 0, 0, 0x1000, 2, 0, false, &w, writes::put) == GPM_INSTRUCTION_GP);
    assert(!w.count);
    assert(gpm_retire_rdpmc(&pmu, true, gpr, 3, 1u << 8, 0x1000, 2, 0, false, &w, writes::put) == GPM_INSTRUCTION_COMMITTED);
    assert(w.count == 1 && w.fields[0] == 0x681e);
    puts("RDPMC retirement: shared CPU protocol, GP admission and partial commit failures PASS");
}
