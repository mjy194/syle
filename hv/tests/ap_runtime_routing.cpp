#include "../../hvpp/vm/ap_runtime.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_glue.h"
extern "C" {
#include "../../hv/core/firmware_ap.h"
#include "../../hv/firmware_timer_100m_mmio.h"
#include "../../hv/firmware_apic_exit.h"
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/guest_mmio_mov.h"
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
            unsigned primes{}, settles{}, drains{}, failures{}, owner{}, syncs{}, samples{}, nested_calls{};
            bool launched{}, reject_receipt{}, reject_restore{}, nested{}, nested_fail{};
    } group;

    using fmp_cpu_mask = __uint128_t;
    constexpr unsigned FW_CPU_COUNT = 66;
    constexpr auto fmp_cpu_bit(unsigned id) { return fmp_cpu_mask{1} << id; }
    struct { unsigned selected_ap{}; } firmware_vm;
    struct {
            struct { lvs_result run{LVS_EXIT}; } aps[FW_CPU_COUNT - 1];
    } host_pool;
    vmx_nested_glue nested_glue() { return {}; }
    bool clock_sync() { ++group.syncs; return true; }
    extern "C" bool firmware_ap_sample() { assert(!group.launched); ++group.samples; return true; }
    extern "C" bool vmx_nested_glue_resume_cpu(const vmx_nested_glue *, unsigned id, bool *nested) {
        assert(id == group.owner && group.syncs == 1 && group.samples == 1);
        ++group.nested_calls;
        *nested = group.nested;
        return !group.nested_fail;
    }
    bool switch_vmcs(uint64_t from, uint64_t to) {
        const auto id = firmware_vm.selected_ap;
        if (from == 1 && to == 2) {
            assert(!group.owner);
            group.owner = id;
            return true;
        }
        assert(from == 2 && to == 1 && group.owner == id);
        group.owner = 0;
        return !group.reject_restore;
    }
    struct fatal_restore {};
    [[noreturn]] void fatal() { throw fatal_restore{}; }
    bool firmware_ap_failure(const char *, bool current_exit) {
        assert(!current_exit);
        ++group.failures;
        return false;
    }
    extern "C" bool firmware_ap_prepare_entry(unsigned *vector) {
        assert(!group.launched && group.owner == firmware_vm.selected_ap);
        ++group.primes;
        *vector = 0x30 + group.owner;
        return true;
    }
    void fmp_l1_group_run(fmp_cpu_mask mask, lvs_result *bsp_outcome) {
        assert(mask == (fmp_cpu_bit(1) | fmp_cpu_bit(65)) && !group.owner && group.primes == 2);
        group.launched = true;
        if (bsp_outcome)
            *bsp_outcome = LVS_EXIT;
    }
    bool firmware_ap_collect_exit(lvs_result run, unsigned vector) {
        assert(run == LVS_EXIT && group.launched && group.owner == firmware_vm.selected_ap &&
               vector == 0x30 + group.owner && !group.drains);
        ++group.settles;
        return !(group.reject_receipt && group.owner == 65);
    }
    extern "C" bool firmware_ap_dispatch_burst(bool collected, unsigned vector) {
        assert(group.owner == firmware_vm.selected_ap);
        if (collected)
            assert(group.settles == 2 && !vector);
        else
            assert(group.nested_calls == 1 && vector == 0x30 + group.owner);
        ++group.drains;
        return true;
    }
    extern "C" bool syle_vm_clock_sync() { return clock_sync(); }
    extern "C" void firmware_ap_group_set_id(unsigned id) { firmware_vm.selected_ap = id; }
    extern "C" bool firmware_ap_select_entry(unsigned id) {
        firmware_ap_group_set_id(id);
        return switch_vmcs(1, 2);
    }
    extern "C" void firmware_ap_restore_bsp() { if (!switch_vmcs(2, 1)) fatal(); }
    extern "C" void firmware_ap_trace_enter(unsigned) {}
    extern "C" bool firmware_ap_trace_leave(unsigned) { return true; }
    extern "C" bool firmware_ap_burst_failure(const char *where, bool current) { return firmware_ap_failure(where, current); }
    extern "C" void firmware_ap_group_run(uint64_t low, uint64_t high, lvs_result *bsp) {
        fmp_l1_group_run((fmp_cpu_mask{high} << 64) | low, bsp);
    }
    extern "C" bool firmware_ap_group_collect(unsigned id, unsigned v) {
        return firmware_ap_collect_exit(host_pool.aps[id - 1].run, v);
    }
    extern "C" void firmware_ap_group_trace(const unsigned *vectors) {
        assert(vectors[1] == 0x31 && vectors[65] == 0x71 && !group.owner);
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

    assert(syle_ap_route_vm_ipi({&group, 1}, 4, 0, 1u << 24, 0x41, false, lookup, nullptr));

    lvs_result outcome{};
    assert(syle_ap_group_native(FW_CPU_COUNT, 2, 2, &outcome) && outcome == LVS_EXIT && group.drains == 2 && !group.owner &&
           firmware_vm.selected_ap == 1);
    group = {};
    group.reject_receipt = true;
    assert(!syle_ap_group_native(FW_CPU_COUNT, 2, 2, nullptr) && group.settles == 2 && !group.drains && !group.owner);
    group = {};
    group.reject_restore = true;
    try {
        (void)syle_ap_group_native(FW_CPU_COUNT, 2, 2, nullptr);
        assert(false);
    } catch (const fatal_restore &) {
        assert(!group.launched && !group.owner);
    }
    for (unsigned variant = 0; variant < 3; ++variant) {
        group = {};
        group.nested = variant == 1;
        group.nested_fail = variant == 2;
        firmware_vm.selected_ap = 1;
        const auto glue = nested_glue();
        assert(syle_ap_step_native(firmware_vm.selected_ap, &glue) == !group.nested_fail);
        assert(group.nested_calls == 1 && group.primes == unsigned(variant == 0) &&
               group.drains == group.primes && !group.owner);
    }
    {
        /* syle_ap_bsp_lapic_mmio + syle_ap_bsp_icr_mmio fail-closed preflight & routing. */
        struct bsp_mmio_mock {
            unsigned decode_calls{0}, fiap_calls{0}, prep_calls{0}, reg_calls{0}, gpr_wr_calls{0}, ipi_calls{0};
            uint32_t last_off{0}, last_val{0}, last_ipi_low{0};
            uint64_t last_gpr_val{0};
            bool want_write{false};
            uint8_t want_reg{0};
            uint64_t want_store{0}, want_next_rip{0x2004u};
        };
        static bsp_mmio_mock *g_bm = nullptr;
        bsp_mmio_mock bm{};
        g_bm = &bm;
        auto decode_cb = [](const fmm_memory *, const fat_exit *, const uint64_t[15], guest_mmio_mov *mov) -> bool {
            ++g_bm->decode_calls;
            *mov = {};
            mov->write = g_bm->want_write;
            mov->reg = g_bm->want_reg;
            mov->store_value = g_bm->want_store;
            mov->next_rip = g_bm->want_next_rip;
            return true;
        };
        fmm_memory mem{};
        fat_exit ex{};
        ex.physical = UINT64_C(0xfee000f0);
        ex.rflags = 0x10202u;
        uint64_t gpr[15]{};
        bool handoff = false;
        syle_ap_bsp_lapic_mmio_ops lo{};
        lo.ctx = &bm; lo.gpr = gpr; lo.handoff = &handoff;
        lo.decode_mov = decode_cb;
        lo.fiap_mmio_read = [](void *c, const fmm_memory *, const fat_exit *) -> bool {
            ++static_cast<bsp_mmio_mock *>(c)->fiap_calls; return true;
        };
        lo.prepare_handoff = [](void *c) -> bool {
            ++static_cast<bsp_mmio_mock *>(c)->prep_calls; return true;
        };
        lo.lapic_reg = [](void *c, unsigned id, uint32_t off, bool w, uint32_t *v) -> bool {
            auto &m = *static_cast<bsp_mmio_mock *>(c);
            assert(id == 0u);
            ++m.reg_calls; m.last_off = off;
            if (w) m.last_val = *v; else *v = 0x1ffu;
            return true;
        };
        lo.reg_write = [](void *c, unsigned, uint64_t v) -> bool {
            auto &m = *static_cast<bsp_mmio_mock *>(c);
            ++m.gpr_wr_calls; m.last_gpr_val = v; return true;
        };
        lo.wr = [](uint32_t f, uint64_t v) -> bool {
            if (f == 0x681eu) g_bm->want_next_rip = v;
            else if (f == 0x6820u) assert(v == 0x202u);
            return true;
        };
        {
            auto bad = lo; bad.prepare_handoff = nullptr;
            assert(!syle_ap_bsp_lapic_mmio(&mem, &ex, &bad) && bm.decode_calls == 0u && !handoff);
        }
        bm.want_write = false;
        assert(syle_ap_bsp_lapic_mmio(&mem, &ex, &lo) && bm.fiap_calls == 1u && !handoff);
        bm.want_write = true; bm.want_store = 0x1ffu;
        assert(!syle_ap_bsp_lapic_mmio(&mem, &ex, &lo) && bm.prep_calls == 0u && !handoff);
        bm.want_store = 0x0ffu;
        assert(syle_ap_bsp_lapic_mmio(&mem, &ex, &lo) && bm.prep_calls == 1u && handoff && bm.reg_calls == 1u);
        lo.fiap_mmio_read = nullptr; lo.prepare_handoff = nullptr;
        bm.want_write = false;
        assert(syle_ap_bsp_lapic_mmio(&mem, &ex, &lo) && bm.gpr_wr_calls == 1u && bm.last_gpr_val == 0x1ffu);

        startup_fixture sf{};
        const auto sops = sf.bind();
        uint32_t icr_high = 2u << 24u, icr_low = 0u;
        syle_ap_bsp_icr_mmio_ops io{};
        io.ctx = &bm; io.gpr = gpr; io.handoff = true;
        io.icr_high = &icr_high; io.icr_low = &icr_low;
        io.start_ops = &sops; io.decode_mov = decode_cb;
        io.send_ipi = [](void *c, unsigned sender, uint32_t, uint32_t low) -> bool {
            auto &m = *static_cast<bsp_mmio_mock *>(c);
            assert(sender == 0u);
            ++m.ipi_calls; m.last_ipi_low = low; return true;
        };
        static unsigned g_icr_wr_calls = 0;
        g_icr_wr_calls = 0;
        io.wr = [](uint32_t f, uint64_t v) -> bool {
            ++g_icr_wr_calls;
            if (f == 0x681cu) g_bm->last_gpr_val = v;
            else if (f == 0x6820u) assert(v == 0x202u);
            return true;
        };
        bm.decode_calls = 0u;
        {
            auto bad = io; bad.send_ipi = nullptr;
            assert(!syle_ap_bsp_icr_mmio(&mem, &ex, &bad) && bm.decode_calls == 0u);
        }
        ex.physical = UINT64_C(0xfee00310);
        bm.want_write = true; bm.want_store = 0x02abcdefu;
        assert(syle_ap_bsp_icr_mmio(&mem, &ex, &io) && icr_high == 0x02000000u);
        ex.physical = UINT64_C(0xfee00300);
        bm.want_store = 0x00000045u;
        assert(syle_ap_bsp_icr_mmio(&mem, &ex, &io) && bm.ipi_calls == 1u && icr_low == 0x45u);
        bm.want_store = (5u << 8u) | (1u << 14u) | (1u << 15u);
        assert(syle_ap_bsp_icr_mmio(&mem, &ex, &io) && sf.resets == 1u && icr_low == bm.want_store);
        ex.physical = UINT64_C(0xfee00310);
        bm.want_write = false; bm.want_reg = 4u;
        assert(syle_ap_bsp_icr_mmio(&mem, &ex, &io) && bm.last_gpr_val == 0x02000000u);
        bm.want_reg = 0u; gpr[0] = 0u;
        assert(syle_ap_bsp_icr_mmio(&mem, &ex, &io) && gpr[0] == 0x02000000u);
        /* Invalid decoded register (>=16) on read must fail closed with zero VMCS writes (RF untouched). */
        g_icr_wr_calls = 0u;
        bm.want_write = false; bm.want_reg = 16u;
        assert(!syle_ap_bsp_icr_mmio(&mem, &ex, &io) && g_icr_wr_calls == 0u);
    }
    {
        /* syle_ap_publish_lane_run: fail-closed preflight, nested/clock/IPI bursts, restore fatal. */
        struct pub_mock {
            unsigned selected{99u}, sw_calls{0}, disp_calls{0}, tsc_calls{0}, prep_calls{0}, run_calls{0}, col_calls{0}, fatal_calls{0};
            bool runnable{true}, fail_restore{false};
            uint64_t reason{0}, operand{0}, rflags{0};
            unsigned budget{0};
            static bool sw(void *c, uint64_t from, uint64_t to) {
                auto &m = *static_cast<pub_mock *>(c);
                ++m.sw_calls;
                if (m.fail_restore && from == 0x2000u && to == 0x1000u) return false;
                return true;
            }
            static bool disp(void *c) {
                auto &m = *static_cast<pub_mock *>(c);
                ++m.disp_calls;
                if (m.budget) --m.budget;
                if (!m.budget) m.reason = 0u;
                return true;
            }
            static bool tsc(void *c) { ++static_cast<pub_mock *>(c)->tsc_calls; return true; }
            static bool prep(void *c, unsigned *v) { ++static_cast<pub_mock *>(c)->prep_calls; *v = 0x44u; return true; }
            static lvs_result run(void *c) { ++static_cast<pub_mock *>(c)->run_calls; return LVS_EXIT; }
            static bool col(void *c, lvs_result, unsigned) { ++static_cast<pub_mock *>(c)->col_calls; return true; }
            static void fat(void *c) { ++static_cast<pub_mock *>(c)->fatal_calls; }
        };
        pub_mock pm{};
        static pub_mock *g_pm = nullptr;
        g_pm = &pm;
        syle_ap_publish_lane_ops po{};
        po.ctx = &pm; po.selected_ap = &pm.selected; po.bsp_page = 0x1000u; po.ap_page = 0x2000u;
        po.cpu_count = 64u; po.nested_enabled = true;
        po.ap_runnable = &pm.runnable; po.ap_last_reason = &pm.reason; po.ap_last_operand = &pm.operand;
        po.switch_page = pub_mock::sw; po.dispatch_entry = pub_mock::disp;
        po.is_nested_register_exit = [](uint64_t r) -> bool { return r == 25u; };
        po.is_clock_read_exit = [](uint64_t r) -> bool { return r == 16u; };
        po.tsc_update = pub_mock::tsc; po.prepare_entry = pub_mock::prep;
        po.run_ap = pub_mock::run; po.collect_exit = pub_mock::col;
        po.rd = [](uint32_t f, uint64_t *v) -> bool { if (f != 0x6820u) return false; *v = g_pm->rflags; return true; };
        po.fatal = pub_mock::fat;
        /* Fail-closed preflight: missing nested or cpu>32 callbacks -> zero switches, selected_ap untouched. */
        {
            auto bad = po; bad.is_nested_register_exit = nullptr;
            assert(!syle_ap_publish_lane_run(2u, &bad) && pm.sw_calls == 0u && pm.selected == 99u);
            bad = po; bad.prepare_entry = nullptr;
            assert(!syle_ap_publish_lane_run(2u, &bad) && pm.sw_calls == 0u && pm.selected == 99u);
        }
        /* Nested register burst (2 extra iterations) + clean restore. */
        pm.reason = 25u; pm.budget = 3u;
        assert(syle_ap_publish_lane_run(2u, &po) && pm.selected == 2u && pm.sw_calls == 2u && pm.run_calls == 2u && pm.disp_calls == 3u);
        /* >32-vCPU xAPIC IPI burst with IF clear stops when budget expires; IF set breaks immediately. */
        pm = {}; pm.reason = 48u; pm.operand = UINT64_C(0xfee00300); pm.rflags = 0u; pm.budget = 3u;
        assert(syle_ap_publish_lane_run(3u, &po) && pm.prep_calls == 2u && pm.tsc_calls == 2u && pm.run_calls == 2u);
        pm = {}; pm.reason = 48u; pm.operand = UINT64_C(0xfee00310); pm.rflags = 512u; pm.budget = 5u;
        assert(syle_ap_publish_lane_run(3u, &po) && pm.prep_calls == 0u && pm.run_calls == 0u);
        /* Restore failure invokes fatal and returns false. */
        pm = {}; pm.fail_restore = true;
        assert(!syle_ap_publish_lane_run(2u, &po) && pm.fatal_calls == 1u);
    }
    {
        /* syle_ap_prepare_entry_run: fail-closed preflight, timer shift/ticks, extended entry paging/TSC. */
        struct pe_mock {
            unsigned ev_calls{0}, pg_calls{0}, tsc_calls{0}, fail_calls{0};
            bool seen_eligible{false};
            uint64_t last_timer{0};
            bool fail_pg{false}, fail_tsc{false};
        } pem{};
        static pe_mock *g_pem = nullptr;
        g_pem = &pem;
        unsigned vec = 0u;
        syle_ap_prepare_entry_ops peo{};
        peo.ctx = &pem; peo.handoff = true; peo.extended_entry = true;
        peo.ia32e = true; peo.irq_active = true; peo.check_host_tsc_uncertainty = true;
        peo.host_tsc_uncertain_ok = false; peo.native_pause = true; peo.cpu_count = 4u; peo.timer_shift = 5u;
        peo.prepare_event = [](void *c, unsigned *v) -> bool { ++static_cast<pe_mock *>(c)->ev_calls; *v = 0x55u; return true; };
        peo.enable_paging = [](void *c) -> bool { auto &m = *static_cast<pe_mock *>(c); ++m.pg_calls; return !m.fail_pg; };
        peo.update_tsc = [](void *c, bool el) -> bool { auto &m = *static_cast<pe_mock *>(c); ++m.tsc_calls; m.seen_eligible = el; return !m.fail_tsc; };
        peo.wr = [](uint32_t f, uint64_t v) -> bool { if (f != 0x482eu) return false; g_pem->last_timer = v; return true; };
        peo.report_failure = [](void *c, const char *, bool) -> bool { ++static_cast<pe_mock *>(c)->fail_calls; return false; };
        /* Missing enable_paging when ia32e && irq_active, or timer_shift >= 64 -> zero callbacks. */
        {
            auto bad = peo; bad.enable_paging = nullptr;
            assert(!syle_ap_prepare_entry_run(&vec, &bad) && pem.ev_calls == 0u);
            bad = peo; bad.timer_shift = 64u;
            assert(!syle_ap_prepare_entry_run(&vec, &bad) && pem.ev_calls == 0u);
        }
        /* Valid run: shift=17 (native_pause), timer_shift=5 -> ticks = (1<<17)>>5 = 4096, eligible=false. */
        assert(syle_ap_prepare_entry_run(&vec, &peo) && vec == 0x55u && pem.pg_calls == 1u &&
               pem.tsc_calls == 1u && !pem.seen_eligible && pem.last_timer == 4096u);
        /* Paging failure invokes report_failure and stops before update_tsc. */
        pem = {}; pem.fail_pg = true;
        assert(!syle_ap_prepare_entry_run(&vec, &peo) && pem.fail_calls == 1u && pem.tsc_calls == 0u);

        /* syle_ap_cpuid_query: fail-closed preflight, nested VMX bit 5, PMU leaf 10 override. */
        cpu_cpuid_result cout{9u, 9u, 9u, 9u};
        syle_ap_cpuid_ops co{};
        co.cpu_id = 1u; co.vcpu_count = 4u; co.advertise_topology = true;
        co.nested_enabled = true; co.extended_identity = true; co.pmu_available = true;
        co.pmu_cpuid_eax = 0x1111u; co.pmu_cpuid_ebx = 0x2222u;
        co.query_base = [](void *, uint32_t, uint32_t, fcp_result *r) -> bool { *r = {1u, 2u, 0u, 4u}; return true; };
        co.apply_identity = [](void *, uint32_t, fcp_result *) {};
        co.apply_xstate = [](void *, uint32_t, uint32_t, fcp_result *) {};
        {
            auto bad = co; bad.apply_xstate = nullptr;
            assert(!syle_ap_cpuid_query(1u, 0u, &cout, &bad) && cout.a == 9u);
        }
        assert(syle_ap_cpuid_query(1u, 0u, &cout, &co) && (cout.c & (1u << 5u)) != 0u);
        assert(syle_ap_cpuid_query(10u, 0u, &cout, &co) && cout.a == 0x1111u && cout.b == 0x2222u && cout.c == 0u);

        /* syle_ap_msr_model_access: fail-closed preflight, PMU/model routing, PAT 0x277 validation. */
        static uint64_t g_pat_val = 0x0007040600070406ull;
        syle_ap_msr_model_ops mo{};
        mo.pmu_msr = [](void *, uint32_t m, bool, uint64_t *) -> cpu_msr_model_result {
            return m == 0x38du ? CPU_MSR_VALID : CPU_MSR_UNKNOWN;
        };
        mo.model_msr = [](void *, uint32_t m, bool, uint64_t *) -> cpu_msr_model_result {
            return m == 0x1bu ? CPU_MSR_GP : CPU_MSR_UNKNOWN;
        };
        mo.pat_types_valid = [](uint64_t v) -> bool { return v != 0xdeadull; };
        mo.rd = [](uint32_t f, uint64_t *v) -> bool { if (f != 0x2804u) return false; *v = g_pat_val; return true; };
        mo.wr = [](uint32_t f, uint64_t v) -> bool { if (f != 0x2804u) return false; g_pat_val = v; return true; };
        uint64_t op = 0u;
        {
            auto bad = mo; bad.wr = nullptr;
            assert(syle_ap_msr_model_access(0x38du, false, &op, &bad) == CPU_MSR_FAILED);
        }
        assert(syle_ap_msr_model_access(0x38du, false, &op, &mo) == CPU_MSR_VALID);
        assert(syle_ap_msr_model_access(0x1bu, false, &op, &mo) == CPU_MSR_GP);
        op = 0xdeadull;
        assert(syle_ap_msr_model_access(0x277u, true, &op, &mo) == CPU_MSR_GP);
        op = 0x06060606ull;
        assert(syle_ap_msr_model_access(0x277u, true, &op, &mo) == CPU_MSR_VALID && g_pat_val == 0x06060606ull);
        op = 0u;
        assert(syle_ap_msr_model_access(0x277u, false, &op, &mo) == CPU_MSR_VALID && op == 0x06060606ull);
    }
    std::puts("AP runtime: targeted IPI and NMI policy, clock bounds, all-group receipt barriers, and INIT/SIPI receipt publication PASS");
}
