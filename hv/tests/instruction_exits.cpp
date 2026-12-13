#include "../../hvpp/support/diag.hpp"
#include <cstring>
#include "../../hvpp/vm/bsp_exits.h"
#include "../../hvpp/vm/ap_runtime.h"
#include "../../hvpp/vm/firmware_observe.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include "../../hvpp/hv/abi/nested_ops.h"

extern "C" {
#include "../core/firmware_ap.h"
#include "../firmware_boot_cpu.h"
#include "../firmware_memory.h"
#include "../firmware_apic_exit.h"
#include "../firmware_cpu_mode_de.h"
#include "../firmware_mmio_memory.h"
#include "../firmware_tsc_read.h"
#include "../mach_profile.h"
}

#include <cassert>
#include <cstdio>

namespace {
    syle_mach_profile profile{};
    bool halted, quiet_admit, model_halt_ok;
    unsigned hlt_calls, pauses, real_pauses, idle_observed;
    fat_result pause_result = FAT_COMMITTED;
    uint64_t pause_flags = 0x202;
    const syle_halt_io halt_io{};

    unsigned writes, fail_write, commits, queries, observed, invalidations, nested_calls, gpes, tsc_calls;
    uint64_t last_write, reject_field, event;
    bool invlpg_ok, cpu_query_ok, identity_ok, debug_gate_ok, tsc_fatal, nested_ok;
    struct firmware_memory memory{};
    ftsc_state tsc{};

    bool yes() { return true; }
    bool quiet_gate() { return quiet_admit; }
    void halt_observation(uint64_t rip, uint64_t flags) {
        assert(rip == 0x1000 && flags == 0x202);
        ++idle_observed;
    }

    void discard_text(const char *) {}
    void discard_hex(uint64_t) {}
    bool write(uint32_t field, uint64_t value) {
        assert(field == 0x681e || field == 0x6820 || field == 0x681c ||
               field == 0x4016 || field == 0x4018 || field == 0x401a);
        if (field == 0x4016 && value == 0x80000b0d)
            ++gpes;
        last_write = value;
        return ++writes != fail_write;
    }
    bool irq_write(void *, uint32_t field, uint64_t value) { return write(field, value); }
    bool read(uint32_t field, uint64_t *value) {
        if (field == reject_field)
            return false;
        switch (field) {
            case 0x0802:
                *value = 0;
                break;
            case 0x4002:
                *value = 1u << 12;
                break;
            case 0x4016:
                *value = event;
                break;
            case 0x681a:
                *value = 0x400;
                break;
            default:
                *value = 0;
                break;
        }
        return true;
    }
    size_t fetch(uint64_t rip, uint8_t out[15]) {
        assert(rip == 0x1000);
        out[0] = 0x0f;
        out[1] = 0x21;
        out[2] = 0xf0;  // MOV RAX, DR6.
        return 3;
    }
    bool query(uint32_t leaf, uint32_t sub, fcp_result *r) {
        assert(sub == 0 && (leaf == 1 || leaf == 10));
        ++queries;
        *r = {1, 2, 3, 4};
        return cpu_query_ok;
    }
    bool identity() { return identity_ok; }
    bool debug_gate(fcmd_gate *) { return debug_gate_ok; }
    bool invlpg(const uint64_t *, uint64_t rip, uint64_t addr, unsigned len, bool scaled) {
        assert(rip == 0x1000 && addr == 0x555 && len == 3 && scaled);
        ++invalidations;
        return invlpg_ok;
    }
    bool commit_fail() {
        ++commits;
        return false;
    }
    void diag_text(const char *text) {
        if (std::strstr(text, "retired_rip=") || std::strstr(text, "guest_read_BS_rip="))
            ++observed;
    }
    syle_nested_status nested(void *, uint32_t id, uint32_t reason, uint64_t rip, uint32_t len, uint64_t q,
                              uint64_t flags) {
        assert(!id && reason == 23 && rip == 0x1000 && len == 3 && q == 0x555 && flags == 0x202);
        ++nested_calls;
        return nested_ok ? SYLE_NESTED_CONTINUE : SYLE_NESTED_FAULT;
    }
}  // namespace
extern "C" {
bool syle_halt_dispatch(fhl_state *, struct firmware_memory *m, const syle_halt_io *io, uint64_t reference,
                        uint64_t pending, uint64_t in_service, uint64_t deadline) {
    assert(m == &memory && io == &halt_io && reference == 8 && pending == 1 && in_service == 1 && deadline == 5);
    ++hlt_calls;
    return model_halt_ok;
}
fat_result fpa_handle(fpa_state *s, struct firmware_memory *m, bool exclusive, void *,
                      bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t),
                      fpa_trace *trace) {
    assert(m == &memory && exclusive && rd && wr);
    ++pauses;
    trace->flags = pause_flags;
    if (pause_result == FAT_COMMITTED)
        ++s->completed;
    return pause_result;
}
fat_result fpa_real_handle(fpa_state *s, struct firmware_memory *m, bool exclusive, uint64_t rip, unsigned len, void *,
                           bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t)) {
    assert(m == &memory && exclusive && rip == 0x1000 && len == 2 && rd && wr);
    ++real_pauses;
    if (pause_result == FAT_COMMITTED)
        ++s->completed;
    return pause_result;
}

const syle_mach_profile *syle_mach_active_profile() { return &profile; }
size_t fmm_fetch(const fmm_memory *m, uint64_t rip, uint8_t out[15]) {
    assert(m->memory == &memory && rip == 0x1000);
    out[0] = 0x0f;
    out[1] = 0x31;
    return 2;
}
fat_result ftsc_read(ftsc_state *state, const struct ftsc_sample *sample, uint64_t gpr[15], const fmm_memory *m,
                     const fat_exit *exit, unsigned len, bool exclusive, void *opaque, lei_write write_next) {
    ++tsc_calls;
    assert(state == &tsc && m->memory == &memory && exit->rip == 0x1000 && exit->reason == 16 && len == 2);
    assert(sample->domain == 0x9000 && sample->epoch == 3 && sample->reference == 8 && sample->cpu == 2);
    assert(sample->source_admitted && exclusive && exit->blocking == 1);
    if (tsc_fatal)
        return FAT_FATAL;
    assert(write_next(opaque, 0x681e, exit->rip + len));
    gpr[0] = 7;
    return FAT_COMMITTED;
}
}

int main() {
    firmware_vcpu_execution cpu{};
    cpu.firmware_apic.epoch = 3;
    cpu.firmware_apic.reference = 8;
    syle_bsp_exit_ops o{};
    o.memory = &memory;
    o.tsc = &tsc;
    o.domain = 0x9000;
    o.clock_cpu = 2;
    o.cpu_count = 4;
    o.read = read;
    o.write = write;
    o.irq_write = irq_write;
    o.fetch = fetch;
    o.query_cpuid = query;
    o.clock_sync = yes;
    o.irq_identity = identity;
    o.tsc_ready = yes;
    o.debug_gate = debug_gate;
    o.invlpg = invlpg;
    o.scaled_tsc = true;
    o.inject_gp = true;
    o.commit_failed = commit_fail;
    o.trace_text = discard_text;
    o.trace_hex = discard_hex;
    syle_diag_sink sink{};
    sink.text = diag_text;
    sink.hex = discard_hex;
    syle::diag::bind(sink, false);
    assert(syle::diag::start());
    firmware_exit_frame f{};
    f.rip = 0x1000;
    f.len = 2;
    f.flags = 0x202;
    f.reason = 10;
    cpu.native.gpr[0] = 1;
    assert(!syle_bsp_exit(nullptr, &f, &o));
    assert(!syle_bsp_exit(&cpu, &f, &o) && queries == 1 && !writes);
    cpu_query_ok = true;
    f.flags = 0x302;
    assert(!syle_bsp_exit(&cpu, &f, &o) && queries == 1);
    f.flags = 0x202;
    f.len = 1;
    assert(!syle_bsp_exit(&cpu, &f, &o) && queries == 1);
    f.len = 2;
    fail_write = 1;
    cpu.native.gpr[1] = 0x55;
    assert(!syle_bsp_exit(&cpu, &f, &o) && commits == 1 && cpu.native.gpr[1] == 2);
    o.profile.smp = o.profile.runtime_smp = true;
    cpu.native.gpr[0] = 1;
    cpu.native.gpr[2] = 0;
    syle_nested_ops nested_ops{};
    nested_ops.handle_insn = nested;
    o.nested = &nested_ops;
    assert(syle_bsp_exit(&cpu, &f, &o) && ((cpu.native.gpr[1] >> 16) & 255) == 4 && (cpu.native.gpr[2] & 32));
    win_cpu_identity brand{};
    brand.signature = 0xaabbccdd;
    o.profile.native_irq_policy = true;
    o.identity = &brand;
    cpu.native.gpr[0] = 1;
    cpu.native.gpr[2] = 0;
    f.rip = 0xfffffffe;
    f.cs = 3;
    f.user_ar = 0xc0fa;
    assert(syle_bsp_exit(&cpu, &f, &o) && last_write == 0 && observed == 1 && cpu.native.gpr[0] == brand.signature);
    cpu.native.gpr[0] = 10;
    cpu.native.gpr[2] = 0;
    cpu.native.pmu_available = true;
    assert(syle_bsp_exit(&cpu, &f, &o) && cpu.native.gpr[0] == GPM_CPUID_EAX);

    f.rip = 0x1000;
    f.cs = 0;
    f.len = 3;
    f.q = 0x555;
    f.reason = 14;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !invalidations);
    identity_ok = true;
    invlpg_ok = true;
    assert(syle_bsp_exit(&cpu, &f, &o) && invalidations == 1);
    f.reason = 23;
    o.nested = nullptr;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !nested_calls);
    o.nested = &nested_ops;
    assert(!syle_bsp_exit(&cpu, &f, &o) && nested_calls == 1);
    nested_ok = true;
    assert(syle_bsp_exit(&cpu, &f, &o) && nested_calls == 2);

    f.reason = 16;
    f.len = 2;
    f.q = 0;
    f.blocking = 2;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !tsc_calls);
    f.blocking = 1;
    reject_field = 0x4002;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !tsc_calls);
    reject_field = 0;
    assert(syle_bsp_exit(&cpu, &f, &o) && tsc_calls == 1 && cpu.native.gpr[0] == 7);
    tsc_fatal = true;
    assert(!syle_bsp_exit(&cpu, &f, &o) && tsc_calls == 2 && commits == 2);

    f.blocking = 0;
    f.reason = 29;
    f.q = 0x16;
    f.len = 3;
    cpu.debug_read.ready = true;
    cpu.native.guest_dr6 = 1u << 14;
    debug_gate_ok = true;
    event = 1;
    assert(!syle_bsp_exit(&cpu, &f, &o));
    event = 0;
    assert(syle_bsp_exit(&cpu, &f, &o) && last_write == 0x1003 && (cpu.native.gpr[0] & (1u << 14)) && observed == 2);
    fail_write = writes + 1;
    assert(!syle_bsp_exit(&cpu, &f, &o) && cpu.debug.failed && cpu.debug_read.failed);
    cpu.debug_read.failed = false;
    f.reason = 0;
    assert(!syle_bsp_exit(&cpu, &f, &o) && cpu.debug_read.failed);

    f.reason = 55;
    cpu.native.gpr[0] = 3;
    cpu.native.gpr[2] = 0;
    cpu.native.gpr[3] = 0;
    assert(!syle_bsp_exit(&cpu, &f, &o));
    cpu.mode.cr4 = FCM_OSXSAVE;
    assert(syle_bsp_exit(&cpu, &f, &o) && cpu.native.guest_xcr0 == 3);
    cpu.native.gpr[2] = 1;
    assert(syle_bsp_exit(&cpu, &f, &o) && gpes == 1 && cpu.gp.pending);
    o.profile.native_irq_policy = false;
    assert(!syle_bsp_exit(&cpu, &f, &o) && gpes == 1);
    auto traced_read = [](void *, uint32_t k, uint64_t *v) { return read(k, v); };
    o.halt_io = &halt_io;
    o.bsp_halted = &halted;
    o.observe_halt = halt_observation;
    o.pause_read = traced_read;
    o.quiescent_gate = quiet_gate;
    o.handoff = true;
    f.reason = 12;
    f.len = 1;
    f.flags = 2;
    cpu.legacy_pic.active = true;
    fail_write = writes + 1;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !halted && !hlt_calls);
    assert(syle_bsp_exit(&cpu, &f, &o) && halted && !hlt_calls && last_write == 0x1001);
    f.flags = 0x202;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !hlt_calls);
    cpu.irq_session.ready = true;
    cpu.irq_session.owner.pending = true;
    cpu.irq_session.owner.in_service = true;
    cpu.irq_session.owner.deadline_bus = 5;
    assert(!syle_bsp_exit(&cpu, &f, &o) && hlt_calls == 1 && !idle_observed);
    model_halt_ok = true;
    assert(syle_bsp_exit(&cpu, &f, &o) && hlt_calls == 2 && idle_observed == 1);
    f.reason = 40;
    f.len = 2;
    cpu.irq_session.ready = false;
    assert(!syle_bsp_exit(&cpu, &f, &o) && !pauses);
    quiet_admit = true;
    assert(syle_bsp_exit(&cpu, &f, &o) && pauses == 1 && cpu.pause.completed == 1);
    pause_result = FAT_FATAL;
    assert(!syle_bsp_exit(&cpu, &f, &o) && pauses == 2 && commits == 3);
    pause_result = FAT_COMMITTED;
    firmware_ap_cpu ap{};
    ap.last_rip = 0x1000;
    syle_ap_pause_ops p{&memory, 5000, 16, true, traced_read, irq_write, true, false};
    assert(syle_ap_pause_exit(&ap, 2, &p) && real_pauses == 1 && ap.pause_until == 8000);
    ap.execution.mode.cr0 = 1;
    ap.pause_until = 0;
    p.native_irq_policy = true;
    assert(syle_ap_pause_exit(&ap, 2, &p) && pauses == 3 && !ap.pause_until && !ap.spin_retry);
    pause_flags = 2;
    assert(syle_ap_pause_exit(&ap, 2, &p) && ap.pause_until == 6000 && ap.spin_retry == 5500);
    pause_result = FAT_REJECTED;
    ap.pause_until = 0;
    assert(!syle_ap_pause_exit(&ap, 2, &p) && !ap.pause_until);
    {
        uint64_t gpr[15]{};
        firmware_exit_frame mf{};
        mf.rip = 0x8000; mf.len = 2; mf.q = 0; mf.flags = 0x202;
        struct { uint64_t pat = 0x1122334455667788ULL; uint64_t rip = 0; unsigned gps = 0, refreshes = 0; bool refresh_ok = true; } st{};
        static decltype(&st) g_st = nullptr;
        g_st = &st;
        syle_bsp_profile_msr_ops mops{};
        mops.ctx = &st;
        mops.pmu_msr = [](void *, uint32_t id, bool write, uint64_t *v) -> int {
            if (id == 0x186u) { if (!write) *v = 0xabcdu; return 1; }
            if (id == 0x187u) return -1;
            return 0;
        };
        mops.pat_types_valid = [](uint64_t v) -> bool { return v != 0xbadu; };
        mops.model_msr = [](void *, uint32_t id, bool write, uint64_t *v, bool *dirty) -> int {
            if (id == 0x200u) { *dirty = true; if (!write) *v = 0x42u; return 1; }
            return 0;
        };
        mops.refresh_mtrr_types = [](void *c) -> bool {
            auto *s = static_cast<decltype(&st)>(c); ++s->refreshes; return s->refresh_ok;
        };
        mops.rd = [](uint32_t f, uint64_t *v) -> bool { if (f == 0x2804u) { *v = g_st->pat; return true; } return false; };
        mops.wr = [](uint32_t f, uint64_t v) -> bool {
            if (f == 0x2804u) { g_st->pat = v; return true; }
            if (f == 0x681eu) { g_st->rip = v; return true; }
            return false;
        };
        mops.inject_gp = [](void *c, uint64_t) -> bool { ++static_cast<decltype(&st)>(c)->gps; return true; };

        assert(syle_bsp_profile_msr(10, &mf, gpr, &mops) == 0);
        gpr[2] = 0x186u;
        assert(syle_bsp_profile_msr(31, &mf, gpr, &mops) == 1 && gpr[0] == 0xabcdu && gpr[3] == 0 && st.rip == 0x8002);
        gpr[2] = 0x187u;
        assert(syle_bsp_profile_msr(31, &mf, gpr, &mops) == 1 && st.gps == 1);
        gpr[2] = 0x277u;
        assert(syle_bsp_profile_msr(31, &mf, gpr, &mops) == 1 && gpr[0] == 0x55667788u && gpr[3] == 0x11223344u);
        gpr[0] = 0xbadu; gpr[3] = 0;
        assert(syle_bsp_profile_msr(32, &mf, gpr, &mops) == 1 && st.gps == 2);
        gpr[0] = 0x06060606u; gpr[3] = 0x06060606u;
        assert(syle_bsp_profile_msr(32, &mf, gpr, &mops) == 1 && st.pat == 0x0606060606060606ULL);
        gpr[2] = 0x200u;
        assert(syle_bsp_profile_msr(32, &mf, gpr, &mops) == 1 && st.refreshes == 1);
        st.refresh_ok = false;
        assert(syle_bsp_profile_msr(32, &mf, gpr, &mops) == -1 && st.refreshes == 2);
        gpr[2] = 0x9999u;
        assert(syle_bsp_profile_msr(31, &mf, gpr, &mops) == 0);
    }
    {
        struct e1_mock {
            uint64_t entry = UINT64_C(0x800000e1), primary = 0x100u, ip = 0x5000u, sp = 0x9000u;
            volatile uint8_t tpr = 0x20u;
            uint64_t gpr[15]{};
            uint32_t entry_status = 1u, resume = 0u;
            unsigned step = 0, calls = 0, writes = 0, reports = 0;
        } em{};
        em.gpr[0] = 0x0du;
        static e1_mock *g_em = nullptr;
        g_em = &em;
        syle_e1_trace_state st{};
        syle_e1_run_ops eops{
            &em, UINT64_C(1) << 59u, &em.tpr, em.gpr, &em.entry_status, &em.resume,
            [](uint32_t f, uint64_t *v) -> bool {
                if (f == 0x4016u) { *v = g_em->entry; return true; }
                if (f == 0x4002u) { *v = g_em->primary; return true; }
                if (f == 0x681eu) { *v = g_em->ip; return true; }
                if (f == 0x681cu) { *v = g_em->sp; return true; }
                if (f == 0x4402u) { *v = 37u; return true; }
                return false;
            },
            [](uint32_t f, uint64_t v) -> bool { if (f == 0x4002u) { g_em->primary = v; return true; } return false; },
            [](uint64_t rip, uint8_t b[15]) -> size_t {
                if (rip == 0x6000u) { b[0] = 0x44; b[1] = 0x0f; b[2] = 0x22; b[3] = 0xc0; return 4; }
                if (rip == 0x6004u) { b[0] = 0x48; b[1] = 0xcf; return 2; }
                return 0;
            },
            [](uint64_t *g, unsigned idx, uint64_t *v) -> bool { *v = g[idx]; return true; },
            [](void *c) -> lvs_result {
                auto *m = static_cast<e1_mock *>(c);
                m->entry_status = 1u;
                if (m->step == 0u) { m->ip = 0x6000u; m->sp = 0x8fc0u; }
                else if (m->step == 1u) { m->ip = 0x6004u; m->tpr = 0xd0u; }
                else { m->ip = 0x5000u; m->sp = 0x9000u; m->tpr = 0x20u; }
                ++m->step;
                return LVS_EXIT;
            },
            [](void *c, unsigned, uint64_t, uint64_t) { ++static_cast<e1_mock *>(c)->calls; },
            [](void *c, unsigned, uint64_t, uint64_t val, unsigned bef, unsigned aft) {
                assert(val == 0x0du && bef == 0x20u && aft == 0xd0u);
                ++static_cast<e1_mock *>(c)->writes;
            },
            [](void *c, const char *, uint64_t, uint64_t) { ++static_cast<e1_mock *>(c)->reports; },
        };
        assert(syle_bsp_e1_run(&st, &eops) == LVS_EXIT && st.active && st.handler_ip == 0x6000u && em.primary == 0x100u);
        em.entry = 0u;
        assert(syle_bsp_e1_run(&st, &eops) == LVS_EXIT && !st.active && em.writes == 1u && em.reports == 1u && em.primary == 0x100u);

        // Round 14 regression: LVS_HOST_DIRTY from run_once must not write VMCS or overwrite status.
        static unsigned dirty_wr_calls = 0u;
        dirty_wr_calls = 0u;
        em.entry = 0x800000e1u;
        em.primary = 0x100u;
        syle_e1_trace_state dirty_st{};
        syle_e1_run_ops dirty_ops = eops;
        dirty_ops.wr = [](uint32_t f, uint64_t v) -> bool {
            ++dirty_wr_calls;
            if (dirty_wr_calls > 1u)
                return false;
            if (f == 0x4002u) { g_em->primary = v; return true; }
            return false;
        };
        dirty_ops.run_once = [](void *) -> lvs_result { return LVS_HOST_DIRTY; };
        assert(syle_bsp_e1_run(&dirty_st, &dirty_ops) == LVS_HOST_DIRTY && dirty_wr_calls == 1u);
    }
    {
        struct gate_mock {
            unsigned q_calls = 0, rd_calls = 0, log_calls = 0;
            bool id_ok = true;
        } gm{};
        static gate_mock *g_gm = nullptr;
        g_gm = &gm;
        auto q_cb = [](void *c) -> bool { ++static_cast<gate_mock *>(c)->q_calls; return true; };
        auto rd_cb = [](uint32_t f, uint64_t *v) -> bool {
            ++g_gm->rd_calls;
            switch (f) {
                case 0x401eu: *v = 0xc2u; return true;
                case 0x201au: *v = 0x101eu; return true;
                case 0x4000u: *v = 0x1fu; return true;
                case 0x2806u: *v = 0x501u; return true;
                case 0x0802u: *v = 0x10u; return true;
                case 0x4816u: *v = 0xa09bu; return true;
                case 0x6804u: *v = 0x20u; return true;
                case 0x6820u: *v = 0x202u; return true;
                case 0x4824u: *v = 0u; return true;
                case 0x4826u: *v = 0u; return true;
                case 0x4016u: *v = 0u; return true;
                case 0x6822u: *v = 0u; return true;
                case 0x681au: *v = 0x400u; return true;
                case 0x4002u: *v = (UINT64_C(1) << 31u) | 0x200u; return true;
                case 0x4408u: *v = 0u; return true;
                default: return false;
            }
        };
        syle_bsp_irq_identity_ops iv{};
        iv.ctx = &gm; iv.current_vmcs = 0x1000u; iv.bsp_vmcs_page = 0x1000u;
        iv.host_ready = true; iv.host_safe = false;
        iv.gate_primary = (UINT64_C(1) << 31u) | 0x200u; iv.expected_primary = iv.gate_primary;
        iv.expected_secondary = 0xc2u; iv.expected_eptp = 0x101eu; iv.expected_pin = 0x1fu;
        iv.gate_entry = 0x200u; iv.efer_allowed_mask = 1u; iv.cr4_allowed_mask = 0x26f8u;
        iv.quiescent = q_cb; iv.rd = rd_cb;
        iv.host_events_exit = [](uint64_t p) -> bool { return p == 0x1fu; };
        iv.cs_identity_ok = [](void *, uint64_t cs, uint64_t ar) -> bool { return cs == 0x10u && (ar & ~UINT64_C(1)) == 0xa09au; };
        assert(!syle_bsp_irq_identity(&iv) && gm.q_calls == 0u && gm.rd_calls == 0u);
        iv.host_safe = true;
        assert(syle_bsp_irq_identity(&iv) && gm.q_calls == 1u && gm.rd_calls == 7u);

        syle_bsp_dirty_admit_ops dv{};
        dv.ctx = &gm; dv.host_safe = false; dv.expected_secondary = 0xc2u; dv.expected_eptp = 0x101eu;
        dv.quiescent = q_cb; dv.rd = rd_cb;
        gm.q_calls = gm.rd_calls = 0u;
        assert(!syle_bsp_dirty_admit(&dv) && gm.q_calls == 0u && gm.rd_calls == 0u);
        dv.host_safe = true;
        assert(syle_bsp_dirty_admit(&dv) && gm.q_calls == 1u && gm.rd_calls == 3u);

        uint64_t rf = 0xaau; uint32_t bl = 0xbbu, ac = 0xccu, pr = 0xddu;
        syle_bsp_irq_snapshot_ops so{};
        so.ctx = &gm; so.resume = true; so.log_fresh_gate = true;
        so.identity = [](void *c) -> bool { return static_cast<gate_mock *>(c)->id_ok; };
        so.rd = rd_cb;
        so.log_gate = [](void *c, uint64_t, uint64_t, uint64_t, uint64_t) { ++static_cast<gate_mock *>(c)->log_calls; };
        gm.id_ok = false;
        assert(!syle_bsp_irq_snapshot(&so, &rf, &bl, &ac, &pr) && rf == 0xaau && bl == 0xbbu && ac == 0xccu && pr == 0xddu && gm.log_calls == 0u);
        gm.id_ok = true;
        assert(syle_bsp_irq_snapshot(&so, &rf, &bl, &ac, &pr) && rf == 0x202u && bl == 0u && ac == 0u && pr == ((1u << 31u) | 0x200u) && gm.log_calls == 1u);
    }
    {
        /* syle_bsp_mode_write: fail-closed preflight, extra CR4 mask, nested VMXE preservation. */
        struct mode_mock {
            unsigned gate_calls{0};
        } mm{};
        auto gate_cb = [](void *c, fcmd_gate *g) -> bool {
            ++static_cast<mode_mock *>(c)->gate_calls;
            *g = {};
            return true;
        };
        auto disp_cb = [](const cpu_control_state *base, uint64_t, fcm_register reg, uint64_t val,
                          const fcmd_gate *, cpu_control_state *out) -> bool {
            *out = *base;
            if (reg == FCM_CR4) out->cr4 = val;
            return val != 0xdeadbeefu;
        };
        cpu_control_state cur{}, out{};
        cur.cr4 = 0x2020u;
        out.cr4 = 0x7777u;
        syle_bsp_mode_write_ops mo{};
        mo.ctx = &mm; mo.ram_size = 0x1000000u;
        mo.extra_cr4_mask = (UINT64_C(1) << 16u) | (UINT64_C(1) << 18u);
        mo.allowed_extra_cr4 = (UINT64_C(1) << 16u);
        mo.nested_policy = true; mo.nested_enabled = true; mo.nested_vmcs_root_active = true;
        mo.read_gate = gate_cb; mo.dispatch_write = disp_cb;
        {
            auto bad = mo; bad.dispatch_write = nullptr;
            assert(!syle_bsp_mode_write(&cur, FCM_CR4, 0x2020u, &out, &bad) && mm.gate_calls == 0u && out.cr4 == 0x7777u);
        }
        assert(!syle_bsp_mode_write(&cur, FCM_CR4, 0x2020u | (UINT64_C(1) << 18u), &out, &mo) &&
               mm.gate_calls == 0u && out.cr4 == 0x7777u);
        assert(!syle_bsp_mode_write(&cur, FCM_CR4, 0x20u, &out, &mo) && mm.gate_calls == 0u && out.cr4 == 0x7777u);
        mo.nested_enabled = false;
        assert(!syle_bsp_mode_write(&cur, FCM_CR4, 0x2020u, &out, &mo) && mm.gate_calls == 0u && out.cr4 == 0x7777u);
        mo.nested_enabled = true;
        assert(syle_bsp_mode_write(&cur, FCM_CR4, 0x2020u | (UINT64_C(1) << 16u), &out, &mo) &&
               mm.gate_calls == 1u && out.cr4 == (0x2020u | (UINT64_C(1) << 16u)));
        out.cr4 = 0x5555u;
        assert(!syle_bsp_mode_write(&cur, FCM_CR4, 0xdeadbeefu | 0x2000u, &out, &mo) && out.cr4 == 0x5555u);
    }
    {
        /* syle_bsp_cr8_access: fail-closed preflight, direct-TPR mode, and firmware-APIC deferred log mode. */
        struct cr8_mock {
            unsigned wr_calls{0}, prio_calls{0}, sample_calls{0}, fw_calls{0};
            uint64_t last_rip{0}, last_rflags{0};
            int fw_rc{0};
            static bool rd_cb(uint32_t f, uint64_t *v) {
                switch (f) {
                    case 0x4002u: *v = (UINT64_C(1) << 19u) | (UINT64_C(1) << 20u); return true;
                    case 0x6800u: *v = 0x80050033u; return true;
                    case 0x6802u: *v = 0x1000u; return true;
                    case 0x6804u: *v = 0x20u; return true;
                    case 0x2806u: *v = 0x501u; return true;
                    case 0x6808u: *v = 0u; return true;
                    case 0x4816u: *v = 0xa09bu; return true;
                    case 0x0802u: *v = 0x10u; return true;
                    case 0x681au: *v = 0x400u; return true;
                    case 0x4016u: *v = 0u; return true;
                    default: return false;
                }
            }
        } cm{};
        static unsigned g_cr8_diag_calls = 0;
        g_cr8_diag_calls = 0;
        firmware_memory *dummy_mem = reinterpret_cast<firmware_memory *>(uintptr_t(0x1000u));
        uint64_t gpr[15]{};
        uint8_t tpr = 0x20u;
        syle_bsp_cr8_ops co{};
        co.ctx = &cm; co.memory = dummy_mem; co.gpr = gpr;
        co.irq_session_ready = true; co.direct_tpr_mode = true; co.direct_irq_active = false;
        co.priority_tpr = &tpr;
        co.diag_rip = [](uint64_t) { ++g_cr8_diag_calls; };
        co.clock_sync = [](void *) -> bool { return true; };
        co.irq_identity = [](void *) -> bool { return true; };
        co.rd = cr8_mock::rd_cb;
        co.select_firmware_apic = [](void *, bool *r) -> bool { *r = true; return true; };
        co.fetch_mem = [](const fmm_memory *, uint64_t, uint8_t b[15]) -> size_t { b[0] = 0x44u; return 4u; };
        co.boot_cr_encoding = [](uint64_t, unsigned, const uint8_t[15], size_t avail) -> bool { return avail == 4u; };
        co.reg_read = [](uint64_t g[15], unsigned, uint64_t *v) -> bool { *v = g[0]; return true; };
        co.reg_write = [](uint64_t g[15], unsigned, uint64_t v) -> bool { g[0] = v; return true; };
        co.irq_write = [](void *c, uint32_t f, uint64_t v) -> bool {
            auto &m = *static_cast<cr8_mock *>(c);
            ++m.wr_calls;
            if (f == 0x681eu) m.last_rip = v;
            if (f == 0x6820u) m.last_rflags = v;
            return true;
        };
        co.on_priority = [](void *c, const char *, uint8_t, uint8_t, uint64_t) { ++static_cast<cr8_mock *>(c)->prio_calls; };
        {
            auto bad = co; bad.select_firmware_apic = nullptr;
            assert(!syle_bsp_cr8_access(0x4000u, 8u, 4u, 0x10202u, 0u, 0u, 0u, &bad) && g_cr8_diag_calls == 0u);
        }
        gpr[0] = 0xdu;
        assert(syle_bsp_cr8_access(0x4000u, 8u, 4u, 0x10202u, 0u, 0u, 0u, &co));
        assert(tpr == 0xd0u && cm.last_rip == 0x4004u && cm.last_rflags == 0x202u && cm.prio_calls == 1u);
        gpr[0] = 0u;
        assert(syle_bsp_cr8_access(0x4004u, 0x18u, 4u, 0x202u, 0u, 0u, 0u, &co));
        assert(gpr[0] == 0xdu && cm.last_rip == 0x4008u);
        syle_bsp_cr8_ops fo{};
        fo.ctx = &cm; fo.memory = dummy_mem; fo.gpr = gpr;
        fo.irq_session_ready = true; fo.direct_tpr_mode = false;
        fo.diag_rip = [](uint64_t) { ++g_cr8_diag_calls; };
        fo.clock_sync = [](void *) -> bool { return true; };
        fo.irq_identity = [](void *) -> bool { return true; };
        fo.rd = cr8_mock::rd_cb;
        fo.sample_log = [](void *c, syle_bsp_cr8_log_state *st) {
            ++static_cast<cr8_mock *>(c)->sample_calls;
            *st = {};
            st->tpr = 0x30u;
        };
        g_cr8_diag_calls = 0;
        assert(!syle_bsp_cr8_access(0x5000u, 8u, 4u, 0x202u, 0u, 0u, 0u, &fo) && g_cr8_diag_calls == 0u);
        fo.firmware_cr8 = [](void *c, bool, const fmm_memory *, const fat_exit *, unsigned) -> int {
            auto &m = *static_cast<cr8_mock *>(c);
            ++m.fw_calls;
            return m.fw_rc;
        };
        cm.fw_rc = 0;
        assert(syle_bsp_cr8_access(0x5000u, 8u, 4u, 0x202u, 0u, 0u, 0u, &fo) && cm.sample_calls == 2u && cm.fw_calls == 1u);
        cm.fw_rc = -1;
        assert(!syle_bsp_cr8_access(0x5000u, 8u, 4u, 0x202u, 0u, 0u, 0u, &fo) && cm.sample_calls == 4u && cm.fw_calls == 2u);
    }
    {
        /* syle_bsp_round_prepare_nested: fail-closed preflight, halted idle vs IRQ/NMI wakeup. */
        struct rn_mock {
            unsigned clock_calls{0}, disk_calls{0}, pmu_calls{0}, wait_calls{0};
            bool nmi{false}, irq_ready{false}, pmu_sets_nmi{false};
        } rm{};
        bool idle = true;
        syle_bsp_round_nested_ops ro{};
        ro.ctx = &rm; ro.poll_guest_devices = true; ro.legacy_pic_active = true;
        ro.interrupts_active = true; ro.nested_halted = true; ro.nested_halt_if = true;
        ro.nmi_pending = &rm.nmi;
        ro.clock_sync = [](void *c) -> bool { ++static_cast<rn_mock *>(c)->clock_calls; return true; };
        ro.disk_tick = [](void *c) -> bool { ++static_cast<rn_mock *>(c)->disk_calls; return true; };
        ro.managed_input = [](void *) -> bool { return true; };
        ro.poll_ps2 = [](void *) -> bool { return true; };
        ro.poll_bus_lines = [](void *) -> bool { return true; };
        ro.poll_pmu = [](void *c) {
            auto &m = *static_cast<rn_mock *>(c);
            ++m.pmu_calls;
            if (m.pmu_sets_nmi) m.nmi = true;
        };
        ro.poll_lapic = [](void *, uint64_t *now) -> bool { *now = 100u; return true; };
        ro.select_apic = [](void *c, uint8_t *v) -> bool { *v = 0x55u; return static_cast<rn_mock *>(c)->irq_ready; };
        ro.on_wait_irq = [](void *c) { ++static_cast<rn_mock *>(c)->wait_calls; };
        /* Missing select_apic when nested_halted && nested_halt_if -> zero callbacks, idle=false. */
        {
            auto bad = ro; bad.select_apic = nullptr;
            idle = true;
            assert(!syle_bsp_round_prepare_nested(&idle, &bad) && !idle && rm.clock_calls == 0u);
            bad = ro; bad.poll_pmu = nullptr;
            idle = true;
            assert(!syle_bsp_round_prepare_nested(&idle, &bad) && !idle && rm.clock_calls == 0u);
        }
        /* Halted with no NMI and no eligible IRQ -> idle=true, wait_calls=1. */
        assert(syle_bsp_round_prepare_nested(&idle, &ro) && idle && rm.pmu_calls == 1u && rm.wait_calls == 1u);
        /* Halted with eligible IRQ -> idle=false. */
        rm.irq_ready = true;
        assert(syle_bsp_round_prepare_nested(&idle, &ro) && !idle && rm.wait_calls == 1u);
        /* Halted with PMU raising NMI dynamically -> idle=false even when irq_ready=false. */
        rm.irq_ready = false; rm.pmu_sets_nmi = true;
        assert(syle_bsp_round_prepare_nested(&idle, &ro) && !idle && rm.nmi);
    }
    {
        /* syle_bsp_round_dispatch_primary: fail-closed preflight, fast-path skip, reject report. */
        struct dp_mock {
            unsigned clock_calls{0}, exit_calls{0}, disp_calls{0}, reject_calls{0};
            uint64_t reason_slot{999u}, last_rip{0}, last_q{0};
            bool disp_ok{true};
        } dm{};
        syle_bsp_round_dispatch_ops dpo{};
        dpo.ctx = &dm; dpo.out_reason = &dm.reason_slot; dpo.trace_quiet = false;
        dpo.clock_sync = [](void *c) -> bool { ++static_cast<dp_mock *>(c)->clock_calls; return true; };
        dpo.rd = [](uint32_t f, uint64_t *v) -> bool { *v = (f == 0x681eu) ? 0x1234u : 0x5678u; return true; };
        dpo.report_exit = [](void *c, uint64_t, uint64_t r, uint64_t q) {
            auto &m = *static_cast<dp_mock *>(c); ++m.exit_calls; m.last_rip = r; m.last_q = q;
        };
        dpo.dispatch_bsp = [](void *c, uint64_t) -> bool {
            auto &m = *static_cast<dp_mock *>(c); ++m.disp_calls; return m.disp_ok;
        };
        dpo.report_reject = [](void *c, uint64_t, uint64_t, uint64_t) { ++static_cast<dp_mock *>(c)->reject_calls; };
        /* Missing report_exit when !trace_quiet fails closed with zero callbacks and reason_slot untouched. */
        {
            auto bad = dpo; bad.report_exit = nullptr;
            assert(!syle_bsp_round_dispatch_primary(10u, &bad) && dm.reason_slot == 999u && dm.clock_calls == 0u);
        }
        /* Fast-path reason 1 skips rd/report_exit and dispatches cleanly. */
        assert(syle_bsp_round_dispatch_primary(1u, &dpo) && dm.reason_slot == 1u && dm.exit_calls == 0u && dm.disp_calls == 1u);
        /* Non-fast-path reason 10 reads rip/q, reports exit, and dispatches. */
        assert(syle_bsp_round_dispatch_primary(10u, &dpo) && dm.exit_calls == 1u && dm.last_rip == 0x1234u && dm.last_q == 0x5678u);
        /* Reason > UINT16_MAX skips dispatch_bsp and reports reject. */
        assert(!syle_bsp_round_dispatch_primary(UINT64_C(0x10000), &dpo) && dm.reject_calls == 1u && dm.disp_calls == 2u);
    }
    std::puts(
        "BSP exits: real CPUID/DR/XSETBV handlers, nested/TSC gates, BSP wait-mode retirement, and AP PAUSE pacing "
        "PASS");
}
