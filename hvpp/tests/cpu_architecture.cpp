#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../hv/cpu_abi.h"
#include "../vm/vcpu/vcpu.hpp"

struct fixture {
        lvs_state bank{};
        lvn_context native{};
        fbd_bank debug{};
        vcpu_gp_event gp{};
        vcpu_debug_pf pf{};
        struct vcpu_event_commit event{};
        cpu_control_state mode{};
        uint64_t fields[0x7000]{};
        uint64_t current{0x1000};
        unsigned writes{}, entries{}, fail_write{};
        bool fail_read{}, reject_reentry{};
        syle::vcpu *cpu{};
        syle::cpu_state *retained{};
        lvs_ops ops{this, save, load, read_msr, write_msr, enter};

        static bool save(void *, uint8_t *out) {
            std::memset(out, 0, sizeof(lvs_image::fx));
            return true;
        }

        static bool load(void *, const uint8_t *) {
            return true;
        }

        static bool read_msr(void *, uint32_t, uint64_t *out) {
            *out = 0x123;
            return true;
        }

        static bool write_msr(void *, uint32_t, uint64_t) {
            return true;
        }

        static uint64_t identity(void *p) {
            return static_cast<fixture *>(p)->current;
        }

        static bool read(void *p, uint32_t field, uint64_t *out) {
            auto &f = *static_cast<fixture *>(p);
            if (f.fail_read)
                return false;
            assert(field < 0x7000);
            *out = f.fields[field];
            return true;
        }

        static bool write(void *p, uint32_t field, uint64_t value) {
            auto &f = *static_cast<fixture *>(p);
            assert(field < 0x7000);
            f.fields[field] = value;
            return ++f.writes != f.fail_write;
        }

        static bool enter(void *p) {
            auto &f = *static_cast<fixture *>(p);
            ++f.entries;
            if (f.reject_reentry) {
                uint64_t value = 77;
                assert(!f.cpu->state() && !f.retained->read(CPU_RAX, value) && value == 77);
                assert(!f.retained->stage(CPU_RAX, 123));
                assert(!f.retained->stage_extended(f.bank.guest));
            }
            ++f.native.gpr[0];
            f.fields[0x681e] += 3;
            return true;
        }

        void bind(syle::vcpu &c) {
            cpu = &c;
            native.enabled = true;
            const cpu_state_binding binding{&native, &debug, &gp, &pf, &event};
            assert(c.bind_state(binding));
            const cpu_arch_backend backend{{this, read, write}, identity, {0, ~0ull, 0x2000, ~0ull}, &mode};
            assert(c.bind_architecture(backend) && c.bind_architecture(backend));
            auto other = backend;
            other.fixed.cr0_fixed0 = 1;
            assert(!c.bind_architecture(other));
            retained = c.state();
            assert(retained);
        }
};

static void roundtrip() {
    fixture f;
    assert(lvs_init(&f.bank));
    syle::vcpu cpu(0, f.bank);
    f.bind(cpu);
    auto &state = *cpu.state();
    uint64_t out = 0;
    f.native.gpr[0] = 10;
    assert(state.read(CPU_RAX, out) && out == 10);
    f.native.gpr[0] = 20;
    assert(state.read(CPU_RAX, out) && out == 20);  // external handler update
    assert(state.stage(CPU_RAX, 30) && state.stage(CPU_RSP, 0x9000));
    assert(state.stage(CPU_RIP, 0x100));
    assert(state.stage(CPU_CR0, 0x80000001) && state.stage(CPU_CR4, 0x20) && state.stage(CPU_EFER, 0x100));
    assert(state.stage(CPU_FS_BASE, 0x123000) && state.stage(CPU_TR_SELECTOR, 0x28));
    assert(state.stage(CPU_GDTR_LIMIT, 0x7f) && state.stage(CPU_SYSENTER_EIP, 0x4000));
#ifdef SYLE_WINDOWS_GUEST
        f.native.extra_cr4 = 1u << 18;
        f.native.guest_xcr0 = 1;
        assert(state.stage(CPU_XCR0, 3) && !state.stage(CPU_XCR0, 7));
        assert(state.stage(CPU_DR6, 0xffff0ff0) && !state.stage(CPU_DR6, 1ull << 63));
        assert(state.stage(CPU_PMC0, 0x123) && !state.stage(CPU_PMC1, GPM_MASK + 1));
        assert(state.stage(CPU_PERF_GLOBAL_CTRL, 3) && state.stage(CPU_PERF_PMI_PENDING, 1));
#else
        assert(!state.read(CPU_XCR0, out) && !state.stage(CPU_PMC0, 1));
#endif

    assert(state.read(CPU_RAX, out) && out == 30 && f.native.gpr[0] == 20);
    f.reject_reentry = true;
    assert(cpu.run(&f.ops) == LVS_EXIT && f.entries == 1 && !state.pending());
    assert(f.native.gpr[0] == 31 && f.fields[0x681c] == 0x9000 && f.fields[0x681e] == 0x103);
    assert(f.fields[0x6004] == 0x80000001 && f.fields[0x6804] == 0x2020);
    assert(f.fields[0x2806] == 0x500 && (f.fields[0x4012] & 0x200) && f.mode.ia32e);
#ifdef SYLE_WINDOWS_GUEST
        assert(f.native.guest_xcr0 == 3 && f.native.pmu.counter[0] == 0x123 && f.native.pmu.global == 3 &&
               f.native.pmu.pmi);
#endif

    assert(f.fields[0x680e] == 0x123000 && f.fields[0x80e] == 0x28 && f.fields[0x4810] == 0x7f);
    assert(state.read(CPU_RAX, out) && out == 31 && state.read(CPU_RIP, out) && out == 0x103);
    f.fields[0x681e] = 0x200;
    assert(state.read(CPU_RIP, out) && out == 0x200);
    out = 99;
    f.fail_read = true;
    assert(!state.read(CPU_RIP, out) && out == 99);
    f.fail_read = false;
    assert(!state.stage(CPU_TR_SELECTOR, 0x10000) && !state.stage(CPU_DR7, 0x401));
    assert(!state.read(static_cast<cpu_register>(CPU_REGISTER_COUNT), out));
    assert(cpu.close() && !state.read(CPU_RAX, out));
}

static void failures() {
    for (bool foreign : {false, true}) {
        fixture f;
        assert(lvs_init(&f.bank));
        syle::vcpu cpu(0, f.bank);
        f.bind(cpu);
        auto &state = *cpu.state();
        assert(state.stage(CPU_RIP, 0x123) && state.stage(CPU_RSP, 0x456));
        if (foreign)
            f.current = 0x2000;
        else
            f.fail_write = 2;
        assert(cpu.run(&f.ops) == LVS_BAD_STATE && !f.entries && !cpu.resume());
        assert(foreign ? f.writes == 0 : f.writes == 2);
        assert(!state.valid() && state.pending());  // retained evidence, no replay
        assert(cpu.close());
    }
}

static void extended() {
    fixture f;
    assert(lvs_init(&f.bank));
    syle::vcpu cpu(0, f.bank);
    f.bind(cpu);
    auto &state = *cpu.state();
    lvs_image image{};
    assert(state.read_extended(image));
    image.msr[0] = 0x100000000ull;
    assert(state.stage_extended(image) && state.stage(CPU_STAR, 0x200000000ull));
    assert(state.read_extended(image) && image.msr[0] == 0x200000000ull);
    assert(state.stage_extended(image));
    uint64_t value;
    assert(state.read(CPU_STAR, value) && value == 0x200000000ull);
    assert(syle_vcpu_run_with(&f.bank, &f.ops, nullptr, [](void *, lvs_state *bank, const lvs_ops *ops) {
               assert(bank->guest.msr[0] == 0x200000000ull);
               return syle_hvcpu_run_raw(bank, ops);
           }) == LVS_EXIT);
    assert(state.read_extended(image) && image.msr[0] == 0x123);
    assert(cpu.close());
}

int main() {
    roundtrip();
    failures();
    extended();
    std::puts(
        "Guest cpu_state: staged register/VMCS/control/FX synchronization, identity, failures and callback exclusion "
        "PASS");
    return 0;
}
