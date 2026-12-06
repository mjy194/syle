#include "../../hvpp/vm/ap_runtime.h"
extern "C" {
#include "../../hv/core/firmware_ap.h"
#include "../../hv/firmware_timer_100m_mmio.h"
#include "../../hvpp/vm/vcpu/guest_apic.h"
}

#include <cassert>
#include <cstdio>

namespace {
    guest_apic lapics[4]{};
    unsigned deliveries;
    bool last_fresh;

    guest_apic *lookup(unsigned id) {
        assert(id < 4);
        return &lapics[id];
    }

    void delivered(unsigned, unsigned target, unsigned vector, bool nmi, bool fresh) {
        assert(target < 4 && (nmi ? vector == 2 : vector == 0x40));
        last_fresh = fresh;
        ++deliveries;
    }

    struct group_fixture {
            unsigned primes{}, settles{}, drains{}, failures{}, owner{};
            bool launched{}, traced{}, reject_receipt{}, reject_restore{};
    };

    bool group_call(void *raw, syle_ap_entry_operation op, syle_ap_entry_state *s) {
        auto &f = *static_cast<group_fixture *>(raw);
        switch (op) {
            case SYLE_AP_SAMPLE_TIMER:
                assert(!f.launched);
                return true;
            case SYLE_AP_SWITCH_IN:
                assert(!f.owner);
                f.owner = s->id;
                return true;
            case SYLE_AP_SWITCH_OUT:
                assert(f.owner == s->id);
                f.owner = 0;
                return !f.reject_restore;
            case SYLE_AP_PRIME:
                assert(!f.launched && f.owner == s->id);
                ++f.primes;
                s->vector = 0x30 + s->id;
                return true;
            case SYLE_AP_RUN_GROUP:
                assert(!f.owner && f.primes == 2);
                f.launched = true;
                return true;
            case SYLE_AP_SETTLE:
                assert(f.launched && f.owner == s->id && s->vector == 0x30 + s->id && !f.drains);
                ++f.settles;
                return !(f.reject_receipt && s->id == 65);
            case SYLE_AP_GROUP_TRACE:
                assert(f.settles == 2 && !f.owner && s->vectors[1] == 0x31 && s->vectors[65] == 0x71);
                f.traced = true;
                return true;
            case SYLE_AP_DRAIN:
                assert(f.traced && s->collected && !s->vector && f.owner == s->id);
                ++f.drains;
                return true;
            case SYLE_AP_FAIL_ENTRY:
                ++f.failures;
                return false;
            default:
                assert(false);
                return false;
        }
    }
    struct startup_fixture {
            unsigned selected{3}, resets{}, writes{}, restore_failed{}, fail_write{};
            uint64_t current{1};
            firmware_ap_cpu aps[3]{};
            bool fail_restore{};

            syle_ap_start_ops bind() {
                for (unsigned id = 1; id < 4; ++id) {
                    aps[id - 1].page = id + 1;
                }
                return {this, 4, &selected, 1, aps, switch_page, write, reset, restore_failure};
            }

            static bool switch_page(void *raw, uint64_t from, uint64_t to) {
                auto &f = *static_cast<startup_fixture *>(raw);
                assert(f.current == from);
                assert(from == 1 ? to == f.selected + 1u : to == 1);
                if (to == 1 && f.fail_restore) {
                    return false;
                }
                f.current = to;
                return true;
            }
            static bool write(void *raw, uint32_t field, uint64_t data) {
                auto &f = *static_cast<startup_fixture *>(raw);
                assert(f.current == f.selected + 1u);
                constexpr uint32_t fields[]{0x0802, 0x6808, 0x681e};
                constexpr uint64_t values[]{0x4100, 0x41000, 0};
                const auto i = f.writes++ % 3;
                assert(field == fields[i] && data == values[i]);
                return f.writes != f.fail_write;
            }
            static bool reset(void *raw, unsigned id) {
                auto &f = *static_cast<startup_fixture *>(raw);
                assert(f.selected == id && f.current == 1);
                ++f.resets;
                f.aps[id - 1].initialized = true;
                f.aps[id - 1].runnable = false;
                return true;
            }
            static void restore_failure(void *raw) {
                ++static_cast<startup_fixture *>(raw)->restore_failed;
            }
    };

    void verify_startup() {
        startup_fixture f;
        const auto ops = f.bind();
        constexpr uint32_t init = (5u << 8) | (1u << 14) | (1u << 15);
        constexpr uint32_t deassert = (5u << 8) | (1u << 15);
        constexpr uint32_t startup = (6u << 8) | 0x41u;
        constexpr uint32_t all_ap = 3u << 18;
        const uint32_t ap2 = 2u << 24;
        assert(!syle_ap_start(&ops, 0, init) && !f.resets);
        assert(syle_ap_start(&ops, ap2, startup) && !f.writes && !f.aps[1].runnable);
        assert(syle_ap_start(&ops, ap2, deassert) && !f.resets);
        assert(syle_ap_start(&ops, ap2, init) && f.aps[1].initialized && f.resets == 1 && f.selected == 3);
        assert(syle_ap_start(&ops, ap2, startup) && f.aps[1].runnable && !f.aps[1].initialized && f.writes == 3);
        assert(syle_ap_start(&ops, ap2, startup) && f.writes == 3);
        assert(syle_ap_start(&ops, 0, init | all_ap) && f.resets == 4);
        assert(syle_ap_start(&ops, 0, startup | all_ap) && f.writes == 12 && f.current == 1);
        for (unsigned failure = 1; failure <= 3; ++failure) {
            f = {};
            f.bind();
            f.fail_write = failure;
            assert(syle_ap_start(&ops, ap2, init));
            assert(!syle_ap_start(&ops, ap2, startup) && f.aps[1].initialized && !f.aps[1].runnable);
            assert(f.current == 1 && f.selected == 3 && f.writes == failure);
        }
        f = {};
        f.bind();
        f.fail_restore = true;
        assert(syle_ap_start(&ops, ap2, init));
        assert(!syle_ap_start(&ops, ap2, startup) && f.restore_failed == 1 && f.aps[1].initialized && !f.aps[1].runnable);
        assert(f.selected == 3);
    }
    struct reset_fixture {
            uint64_t page{1};
            unsigned op{}, fail{};
            bool lost{};

            static bool switch_page(void *raw, uint64_t from, uint64_t to) {
                auto &f = *static_cast<reset_fixture *>(raw);
                assert(f.page == from);
                f.page = to;
                return true;
            }
            static bool read(void *raw, uint32_t field, uint64_t *value) {
                auto &f = *static_cast<reset_fixture *>(raw);
                assert(f.page == 2 && field == 0x2804);
                *value = 0x0007040600070406;
                return ++f.op != f.fail;
            }
            static bool program(void *raw) {
                auto &f = *static_cast<reset_fixture *>(raw);
                assert(f.page == 2 && f.op == 1);
                return ++f.op != f.fail;
            }
            static bool write(void *raw, uint32_t field, uint64_t value) {
                auto &f = *static_cast<reset_fixture *>(raw);
                assert(f.page == 2);
                assert(f.op == 2 ? field == 0x2804 && value == 0x0007040600070406 : field == 0x4004 && value == 0x42);
                return ++f.op != f.fail;
            }
            static bool commit(cpu_control_state *dst, const cpu_control_state *src) {
                assert(src->cr0 == 0x60000010 && src->cr4 == 0);
                *dst = *src;
                return true;
            }
            static void restore_failed(void *raw) {
                static_cast<reset_fixture *>(raw)->lost = true;
            }
    };

    void verify_init_reset() {
        for (unsigned fail = 0; fail <= 4; ++fail) {
            reset_fixture f{};
            f.fail = fail;
            firmware_ap_cpu ap{};
            ap.page = 2;
            auto &cpu = ap.execution;
            cpu.mode.cr0 = 0xe0000031;
            cpu.native.gpr[0] = 42;
            const uint64_t regs[15]{7};
            uint64_t backlog = 3;
            ap.starts = 2;
            ap.pause_until = 4;
            ap.tsc_sequence = 5;
            ap.runnable = ap.halt_if = true;
            syle_ap_reset ops{};
            ops.ctx = &f;
            ops.ap = &ap;
            ops.reset_gpr = regs;
            ops.backlog = &backlog;
            ops.runtime_smp = true;
            ops.bsp_page = 1;
            ops.epoch = 1;
            ops.reference = 10;
            ops.max_gap = 100;
            ops.exception_bitmap = 0x42;
            ops.handoff = true;
            ops.switch_page = reset_fixture::switch_page;
            ops.read = reset_fixture::read;
            ops.write = reset_fixture::write;
            ops.program_reset = reset_fixture::program;
            ops.mode_commit = reset_fixture::commit;
            ops.restore_failed = reset_fixture::restore_failed;
            assert(syle_ap_reset_cpu(&ops) == (fail == 0));
            assert(f.page == 1 && !f.lost);
            if (fail) {
                assert(f.op == fail && !ap.initialized && ap.runnable && ap.halt_if && ap.starts == 2);
                assert(cpu.native.gpr[0] == 42 && backlog == 3 && ap.pause_until == 4 && ap.tsc_sequence == 5);
            } else {
                assert(ap.initialized && !ap.runnable && !ap.halt_if && ap.starts == 3);
                assert(cpu.native.gpr[0] == 7 && !backlog && !ap.pause_until && !ap.tsc_sequence && ap.timer.timer.ready);
            }
        }
    }
}  // namespace

extern "C" bool syle_vm_ctx_send_ipi(syle_vm_handle h, uint32_t src, uint32_t dst, uint8_t vec, uint8_t mode) {
    assert(h.owner && src == 0 && dst == 1 && vec == 0x41 && mode == 0);
    return guest_apic_enqueue(lookup(dst), vec, false);
}

int main() {
    verify_startup();
    verify_init_reset();
    for (auto &apic : lapics) {
        guest_apic_init_mode(&apic, 0, false);
        apic.irq.svr |= 0x100;
    }
    assert(syle_ap_route_ipi(4, 0, 2u << 24, 0x40, false, lookup, delivered));
    assert(deliveries == 1 && last_fresh && (lapics[2].irq.irr[2] & 1));
    assert(syle_ap_route_ipi(4, 0, 2u << 24, 0x40, false, lookup, delivered));
    assert(deliveries == 2 && !last_fresh);
    const auto nmi_mask = (3u << 18) | (4u << 8);
    assert(!syle_ap_route_ipi(4, 1, 0, nmi_mask, false, lookup, delivered));
    assert(syle_ap_route_ipi(4, 1, 0, nmi_mask, true, lookup, delivered));
    assert(deliveries == 5 && !lapics[1].nmi_pending && lapics[0].nmi_pending && lapics[3].nmi_pending);

    uint64_t now = 11, backlog = 0;
    assert(!syle_ap_lapic_poll(&lapics[0], 9, 10, &backlog, 0, &now, nullptr) && now == 11);
    assert(!syle_ap_lapic_poll(&lapics[0], UINT64_MAX, 0, &backlog, 0, &now, nullptr) && now == 11);

    group_fixture f{};
    assert(syle_ap_route_vm_ipi({&f, 1}, 4, 0, 1u << 24, 0x41, false, lookup, nullptr));
    const syle_ap_entry_ops ops{&f, group_call, nullptr};
    assert(syle_ap_group(66, 2, 2, nullptr, &ops) && f.drains == 2 && !f.owner);
    f = {};
    f.reject_receipt = true;
    assert(!syle_ap_group(66, 2, 2, nullptr, &ops) && f.settles == 2 && !f.drains && !f.owner);
    f = {};
    f.reject_restore = true;
    assert(!syle_ap_group(66, 2, 2, nullptr, &ops) && !f.launched && !f.owner);
    std::puts("AP runtime: targeted IPI and NMI policy, clock bounds, all-group receipt barriers, and INIT/SIPI receipt publication PASS");
}
