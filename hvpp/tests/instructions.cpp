#include "../vm/vcpu/instructions.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

struct fixture {
        uint64_t g[15]{}, cs{}, flags{0x202}, block{}, vector{}, sample{1000}, adjustment{7};
        unsigned reads{}, writes{}, queries{}, samples{}, gps{}, modeled{}, extended{}, microcode{}, nested{},
            fail_read{}, fail_write{};
        uint32_t fields[3]{};
        uint64_t values[3]{};
        bool good{true};
        cpu_msr_model_result model_result{CPU_MSR_UNKNOWN};

        static bool read(void *raw, uint32_t field, uint64_t *v) {
            auto &f = *static_cast<fixture *>(raw);
            if (++f.reads == f.fail_read)
                return false;
            switch (field) {
                case 0x0802:
                    *v = f.cs;
                    break;
                case 0x6820:
                    *v = f.flags;
                    break;
                case 0x4824:
                    *v = f.block;
                    break;
                case 0x4408:
                    *v = f.vector;
                    break;
                default:
                    assert(false);
            }
            return true;
        }

        static bool write(void *raw, uint32_t field, uint64_t v) {
            auto &f = *static_cast<fixture *>(raw);
            assert(f.writes < 3);
            f.fields[f.writes] = field;
            f.values[f.writes++] = v;
            return f.writes != f.fail_write;
        }

        static bool gp(void *raw) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.gps;
            return f.good;
        }

        static bool query(void *raw, uint32_t leaf, uint32_t sub, cpu_cpuid_result *out) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.queries;
            assert(leaf == 7 && sub == 2);
            *out = {11, 22, 33, 44};
            return f.good;
        }

        static bool clock(void *raw, uint64_t *value) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.samples;
            *value = f.sample;
            return f.good;
        }

        static cpu_msr_model_result model(void *raw, uint32_t, bool, uint64_t *value) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.modeled;
            *value = 0x123456789a;
            return f.model_result;
        }

        static bool supported(void *, uint32_t) {
            return true;
        }

        static bool ext(void *raw, const cpu_instruction *) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.extended;
            return f.good;
        }

        static bool micro(void *raw, const cpu_instruction *) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.microcode;
            return f.good;
        }

        static bool platform(void *raw, uint64_t *value) {
            auto &f = *static_cast<fixture *>(raw);
            *value = 0xbeef;
            return f.good;
        }

        static bool efer(void *raw, uint64_t value) {
            auto &f = *static_cast<fixture *>(raw);
            f.values[2] = value;
            return f.good;
        }

        static bool nested_msr(void *raw, const cpu_instruction *) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.nested;
            return f.good;
        }

        static bool nested_op(void *raw, const cpu_instruction *i, uint64_t flags) {
            assert(flags == 0x202);
            return nested_msr(raw, i);
        }

        cpu_instruction instruction(uint64_t reason) {
            return {g, 0x1000, 2, 0, reason, 0};
        }

        cpu_instruction_io io() {
            return {this, read, write, gp};
        }
};

void cpuid() {
    for (unsigned fail = 0; fail < 3; ++fail) {
        fixture f;
        f.g[0] = 7;
        f.g[2] = 2;
        f.good = fail != 1;
        f.fail_write = fail == 2 ? 1 : 0;
        auto i = f.instruction(10);
        auto io = f.io();
        bool ok = cpu_instruction_cpuid(&i, &io, fixture::query);
        assert(ok == (fail == 0) && f.queries == 1);
        if (fail == 1)
            assert(f.g[0] == 7 && !f.writes);
        else
            assert(f.g[0] == 11 && f.g[1] == 22 && f.g[2] == 33 && f.g[3] == 44 && f.writes == 1);
    }
}

void tsc() {
    for (unsigned failure = 0; failure < 6; ++failure) {
        fixture f;
        f.flags |= 0x10000;
        f.fail_read = failure <= 2 ? failure : 0;
        f.good = failure != 3;
        f.fail_write = failure >= 4 ? failure - 3 : 0;
        auto i = f.instruction(16);
        auto io = f.io();
        cpu_tsc_binding b{100, &f.adjustment, fixture::clock};
        assert(cpu_instruction_tsc(&i, &io, &b) == (failure == 0));
        if (!failure)
            assert(f.g[0] == 907 && f.fields[0] == 0x6820 && f.values[0] == 0x202 && f.fields[1] == 0x681e &&
                   f.values[1] == 0x1002);
    }
    for (uint64_t msr : {0x10u, 0x3bu}) {
        fixture f;
        auto i = f.instruction(32);
        auto io = f.io();
        f.g[0] = 500;
        f.g[2] = msr;
        cpu_tsc_binding b{100, &f.adjustment, fixture::clock};
        assert(cpu_instruction_tsc(&i, &io, &b));
        assert(f.adjustment == (msr == 0x10 ? uint64_t(500 - 900) : 500));
    }
    for (uint64_t reason : {16u, 31u, 32u}) {
        fixture f;
        f.cs = 3;
        auto i = f.instruction(reason);
        auto io = f.io();
        i.cr4 = 4;
        cpu_tsc_binding b{100, nullptr, fixture::clock};
        assert(!cpu_instruction_tsc(&i, &io, &b) && !f.samples && !f.writes);
    }
    fixture f;
    f.cs = 3;
    auto i = f.instruction(16);
    auto io = f.io();
    cpu_tsc_binding b{100, nullptr, fixture::clock};
    assert(cpu_instruction_tsc(&i, &io, &b) && f.g[0] == 900);
}

void msr() {
    for (auto modeled : {CPU_MSR_VALID, CPU_MSR_GP, CPU_MSR_FAILED, CPU_MSR_UNKNOWN}) {
        fixture f;
        f.model_result = modeled;
        f.g[2] = 0x8b;
        auto i = f.instruction(31);
        auto io = f.io();
        cpu_msr_binding b{true,
                          0,
                          0xfee00800,
                          fixture::model,
                          fixture::supported,
                          fixture::ext,
                          fixture::micro,
                          fixture::platform,
                          fixture::efer};
        assert(cpu_instruction_msr(&i, &io, &b) == (modeled != CPU_MSR_FAILED));
        assert(f.modeled == 1 && !f.microcode);
        assert(f.extended == unsigned(modeled == CPU_MSR_UNKNOWN));
        assert(f.gps == unsigned(modeled == CPU_MSR_GP));
        assert(f.writes == unsigned(modeled == CPU_MSR_VALID));
    }
    for (uint64_t index : {0x8bu, 0x17u, 0xc0000080u, 0x1bu, 0xbadu}) {
        fixture f;
        f.g[2] = index;
        auto i = f.instruction(31);
        auto io = f.io();
        cpu_msr_binding b{false,   0x500,          0xfee00800,        nullptr,      nullptr,
                          nullptr, fixture::micro, fixture::platform, fixture::efer};
        assert(cpu_instruction_msr(&i, &io, &b));
        if (index == 0x8b)
            assert(f.microcode == 1 && !f.writes);
        if (index == 0x17)
            assert(f.g[0] == 0xbeef);
        if (index == 0xc0000080)
            assert(f.g[0] == 0x500);
        if (index == 0x1b)
            assert(f.g[0] == 0xfee00800);
        if (index == 0xbad)
            assert(f.gps == 1 && !f.writes);
    }
    fixture f;
    f.g[2] = 0xc0000080;
    f.g[0] = 0x900;
    auto i = f.instruction(32);
    auto io = f.io();
    cpu_msr_binding b{false, 0, 0xfee00800, fixture::model, nullptr, nullptr, nullptr, nullptr, fixture::efer};
    assert(cpu_instruction_msr(&i, &io, &b) && f.values[2] == 0x900);
    f = {};
    f.g[2] = 0x1b;
    i = f.instruction(32);
    io = f.io();
    assert(cpu_instruction_msr(&i, &io, &b) && f.gps == 1 && !f.writes);
    f = {};
    f.g[2] = 0xc0000080;
    f.good = false;
    i = f.instruction(32);
    io = f.io();
    assert(!cpu_instruction_msr(&i, &io, &b) && !f.writes);
}

void nested() {
    for (unsigned fail = 0; fail <= 7; ++fail) {
        fixture f;
        f.fail_read = fail <= 4 ? fail : 0;
        f.cs = fail == 5 ? 3 : 0;
        f.block = fail == 6 ? 1 : 0;
        f.vector = fail == 7 ? 0x80000000 : 0;
        auto i = f.instruction(23);
        auto io = f.io();
        cpu_nested_binding b{fixture::nested_msr, fixture::nested_op};
        assert(cpu_instruction_nested(&i, &io, &b) == (fail == 0));
        assert(f.nested == unsigned(fail == 0) && !f.writes);
    }
    fixture f;
    auto i = f.instruction(31);
    auto io = f.io();
    cpu_nested_binding b{fixture::nested_msr, fixture::nested_op};
    assert(cpu_instruction_nested(&i, &io, &b) && f.nested == 1);
    i.reason = 32;
    assert(!cpu_instruction_nested(&i, &io, &b) && f.nested == 1);
}

int main() {
    cpuid();
    tsc();
    msr();
    nested();
    puts("CPU instructions: CPUID/TSC/MSR/nested state, precedence and failure contracts PASS");
}
