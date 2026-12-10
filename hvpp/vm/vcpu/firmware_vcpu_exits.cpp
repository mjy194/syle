// Unified firmware vCPU instruction/idle exit handlers (debug read, TSC read, halt, pause).
#include "../../../hv/firmware_debug_read.h"
#include "../../../hv/firmware_tsc_read.h"
#include "../../../hv/arch/x86/code_segment.h"
#include "../../../hv/firmware_halt.h"
#include "idle_pol.hpp"
#include "../../../hv/firmware_pause.h"
#include "../../../hv/arch/x86/vmx/retire.h"

namespace {

fat_result fatal(fdr_bank *b) noexcept {
    b->failed = true;
    b->busy = false;
    return FAT_FATAL;
}

constexpr bool canonical(uint64_t a) noexcept {
    return a <= UINT64_C(0x7fffffffffff) || a >= UINT64_C(0xffff800000000000);
}

}  // namespace

bool fdr_init(fdr_bank *b, uint64_t d, uint64_t v) {
    if (!b || b->ready || b->failed || b->busy || b->domain || b->vmcs || !d || !v)
        return false;
    *b = fdr_bank{};
    b->domain = d;
    b->vmcs = v;
    b->ready = true;
    return true;
}

fat_result fdr_read(fdr_bank *b, const fdr_gate *gate, uint64_t g[15], const fmm_memory *m, const fat_exit *e,
                    unsigned len, bool exclusive, void *c, lei_write w) {
    if (!exclusive)
        return FAT_REJECTED;
    if (b && b->busy)
        return fatal(b);
    if (!b || !b->ready || b->failed || !gate || !g || !m || !e || !w || gate->domain != b->domain ||
        gate->vmcs != b->vmcs || !gate->debug_events_absent || (gate->primary_controls >> 32) ||
        !(gate->primary_controls & (UINT64_C(1) << 23)) || gate->debugctl || e->reason != 29 || len != 3 || e->ds_base ||
        e->es_base || e->ss_base || e->vectoring || e->entry_event || e->blocking || e->pending_debug ||
        e->dr7 != 0x400 || !(e->rflags & 2u) || (e->rflags & ~UINT64_C(0x250ed7)) || !canonical(e->rip) ||
        e->rip > UINT64_MAX - 3 || !canonical(e->rip + 3))
        return FAT_REJECTED;
    const uint64_t dr = e->qualification & 7u;
    if (e->qualification != (0x10u | dr) || dr == 4 || dr == 5)
        return FAT_REJECTED;
    uint8_t bytes[15]{};
    const size_t n = fmm_fetch(m, e->rip, bytes);
    if (n < 3 || bytes[0] != 0x0f || bytes[1] != 0x21 || bytes[2] != (0xc0u | (dr << 3)))
        return FAT_REJECTED;
    const uint64_t value = dr == 6 ? UINT64_C(0xffff0ff0) : (dr == 7 ? UINT64_C(0x400) : UINT64_C(0));
    b->busy = true;
    if (((e->rflags & 0x10000u) && (!w(c, 0x6820, e->rflags & ~UINT64_C(0x10000)) || b->failed || !b->busy)) ||
        !w(c, 0x681e, e->rip + 3) || b->failed || !b->busy)
        return fatal(b);
    b->busy = false;
    g[0] = value;
    return FAT_COMMITTED;
}

// --- Folded from firmware_tsc_read.cpp ---
static fat_result fatal(ftsc_state *s) {
    s->failed = true;
    s->busy = false;
    return FAT_FATAL;
}


bool ftsc_init(ftsc_state *s, uint64_t d, uint64_t e, uint64_t r, uint64_t gap, uint32_t cpu) {
    if (!s || s->ready || s->failed || s->busy || s->domain || s->epoch || s->origin || s->last || s->max_gap || !d ||
        !e || !gap)
        return false;
    *s = {};
    s->domain = d;
    s->epoch = e;
    s->origin = r;
    s->last = r;
    s->max_gap = gap;
    s->cpu = cpu;
    s->ready = true;
    return true;
}

bool ftsc_sample(ftsc_state *s, uint64_t d, uint64_t e, uint32_t cpu, uint64_t r) {
    if (!s || !s->ready || s->failed)
        return false;
    if (s->busy || d != s->domain || e != s->epoch || cpu != s->cpu || r < s->last || r < s->origin ||
        r - s->last > s->max_gap) {
        fatal(s);
        return false;
    }
    s->last = r;
    return true;
}

fat_result ftsc_read(ftsc_state *s, const struct ftsc_sample *t, uint64_t g[15], const fmm_memory *m, const fat_exit *e,
                     unsigned len, bool exclusive, void *c, lei_write w) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || !s->ready || s->failed)
        return FAT_REJECTED;
    if (!t || !t->source_admitted || t->domain != s->domain || t->epoch != s->epoch || t->cpu != s->cpu ||
        t->reference != s->last || t->reference < s->origin)
        return fatal(s);
    if (!g || !m || !e || !w || len != 2 || !ftsc_handles(s, e->reason, static_cast<uint32_t>(g[2])) ||
        e->qualification || e->vectoring || e->entry_event ||
        (e->blocking && !(e->reason == 16 && e->blocking == 1 && (e->rflags & 0x200))) || e->pending_debug ||
        e->dr7 != 0x400 || !(e->rflags & 2) || (e->rflags & ~UINT64_C(0x250ed7)) || !canonical(e->rip) ||
        e->rip > UINT64_MAX - 2 || !canonical(e->rip + 2))
        return FAT_REJECTED;
    uint8_t bytes[15];
    const size_t n = fmm_fetch(m, e->rip, bytes);
    const bool write = e->reason == 32;
    const bool msr = e->reason != 16;
    if (msr && (m->cs_selector & 3))
        return FAT_REJECTED;
    if (n < 2 || bytes[0] != 0x0f || bytes[1] != (write ? 0x30 : msr ? 0x32 : 0x31))
        return FAT_REJECTED;
    const uint64_t elapsed = t->reference - s->origin;
    const bool adjust_msr = msr && static_cast<uint32_t>(g[2]) == 0x3b;
    const uint64_t value = adjust_msr ? s->adjustment : elapsed + s->adjustment;
    const uint64_t next = x86_flat_user_next_ip(m->cs_selector, m->cs_ar, e->rip + 2);
    s->busy = true;
    /* Completing the instruction following STI ends its interrupt shadow. */
    if ((e->blocking && (!w(c, 0x4824, 0) || s->failed || !s->busy)) ||
        ((e->rflags & 0x10000) && (!w(c, 0x6820, e->rflags & ~UINT64_C(0x10000)) || s->failed || !s->busy)) ||
        !w(c, 0x681e, next) || s->failed || !s->busy)
        return fatal(s);
    if (write) {
        const uint64_t operand =
            (static_cast<uint64_t>(static_cast<uint32_t>(g[3])) << 32) | static_cast<uint32_t>(g[0]);
        s->adjustment = adjust_msr ? operand : operand - elapsed;
    } else {
        g[0] = static_cast<uint32_t>(value);
        g[3] = static_cast<uint32_t>(value >> 32);
    }
    s->busy = false;
    return FAT_COMMITTED;
}

// --- Folded from firmware_halt.cpp ---

static fat_result fatal(fhl_state *s) {
    s->failed = true;
    s->busy = false;
    return FAT_FATAL;
}

static bool flags_ok(uint64_t f) { return syle::idle_pol::flags_ok(f); }

static bool store(fhl_state *s, void *c, bool (*w)(void *, uint32_t, uint64_t), uint32_t f, uint64_t v) {
    return w(c, f, v) && !s->failed && s->busy;
}

fat_result fhl_handle(fhl_state *s, firmware_memory *memory, bool exclusive, bool supported, void *c,
                      bool (*r)(void *, uint32_t, uint64_t *), bool (*w)(void *, uint32_t, uint64_t),
                      fhl_trace *trace) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || s->failed || s->halted || s->completed == UINT64_MAX || !memory || !r || !w || !supported)
        return FAT_REJECTED;
    static constexpr uint32_t fields[] = {0x4402, 0x681e, 0x440c, 0x6820, 0x4824, 0x6822, 0x681a, 0x4016,
                                          0x4408, 0x4002, 0x401e, 0x4012, 0x2802, 0x6800, 0x6802, 0x6804,
                                          0x2806, 0x6808, 0x4816, 0x0802, 0x4826, 0x4818, 0x4000};
    uint64_t v[sizeof fields / sizeof *fields];
    for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++)
        if (!r(c, fields[i], &v[i]))
            return FAT_REJECTED;
    fhl_trace t{};
    t.rip = v[1];
    t.flags = v[3];
    t.blocking = v[4];
    t.activity = v[20];
    t.reason = v[0];
    if (trace)
        *trace = t;
    bool controls_ok = v[10] == 0xc2;
    /* Scaled execution uses a VMCS offset and executes RDTSC directly.
     * Admission follows the active controls, independently of the Guest profile. */
    controls_ok |= v[10] == (0xc2 | (1u << 25)) && (v[9] & ((1u << 12) | (1u << 3))) == (1u << 3);
    if (v[0] != 12 || v[2] != 1 || !flags_ok(v[3]) || !(v[3] & 0x200) || v[4] > 2 || v[5] || v[6] != 0x400 || v[7] ||
        v[8] > UINT32_MAX || (v[8] & 0x80000000) || v[9] > UINT32_MAX ||
        (v[9] & UINT64_C(0x80000080)) != UINT64_C(0x80000080) || (v[9] & 4) || !controls_ok || v[11] > UINT32_MAX ||
        !(v[11] & 0x200) || v[12] || v[18] > UINT32_MAX || v[19] > UINT16_MAX || v[20] || v[21] > UINT32_MAX ||
        (v[21] & 0x60) || v[22] > UINT32_MAX || (v[22] & 0x49) != 0x49 || !canonical(v[1]) || v[1] == UINT64_MAX ||
        !canonical(v[1] + 1))
        return FAT_REJECTED;
    fmm_memory m{};
    m.memory = memory;
    m.cr0 = v[13];
    m.cr3 = v[14];
    m.cr4 = v[15];
    m.efer = v[16];
    m.cs_base = v[17];
    m.cs_ar = static_cast<uint32_t>(v[18]);
    m.cs_selector = static_cast<uint16_t>(v[19]);
    uint8_t bytes[15];
    t.available = static_cast<unsigned>(fmm_fetch(&m, t.rip, bytes));
    if (t.available)
        t.opcode = bytes[0];
    if (trace)
        *trace = t;
    if (!t.available || t.opcode != 0xf4)
        return FAT_REJECTED;
    s->busy = true;
    if (((t.flags & 0x10000) && !store(s, c, w, 0x6820, t.flags & ~UINT64_C(0x10000))) ||
        (t.blocking && !store(s, c, w, 0x4824, 0)) || !store(s, c, w, 0x681e, t.rip + 1) || !store(s, c, w, 0x4826, 1))
        return fatal(s);
    s->resume_rip = t.rip + 1;
    s->halt_flags = t.flags & ~UINT64_C(0x10000);
    s->halted = true;
    s->completed++;
    s->busy = false;
    return FAT_COMMITTED;
}

static bool receipt_reason(uint64_t reason) {
#ifdef SYLE_TRACE_E1_CR8
    return syle::idle_pol::receipt_reason(reason, true);
#else
    return syle::idle_pol::receipt_reason(reason, false);
#endif
}

fat_result fhl_after(fhl_state *s, bool exclusive, bool proven, bool injected, bool receipt, void *c,
                     bool (*r)(void *, uint32_t, uint64_t *), bool (*w)(void *, uint32_t, uint64_t), fhl_trace *trace) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || s->failed || !s->halted)
        return FAT_REJECTED;
    if (!proven || !r || !w || injected != receipt)
        return fatal(s);
    static constexpr uint32_t fields[] = {0x4402, 0x681e, 0x6820, 0x4824, 0x4826,
                                          0x6822, 0x681a, 0x4016, 0x4408, 0x4404};
    uint64_t v[sizeof fields / sizeof *fields];
    for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++)
        if (!r(c, fields[i], &v[i]))
            return fatal(s);
    if (trace) {
        *trace = {};
        trace->reason = v[0];
        trace->rip = v[1];
        trace->flags = v[2];
        trace->blocking = v[3];
        trace->activity = v[4];
    }
    uint64_t shadow = v[3];
    /* An exit inside an injected handler can carry virtual-NMI blocking. */
    if (injected)
        shadow &= ~UINT64_C(8);
    if (!flags_ok(v[2]) || shadow > 2 || v[4] > 1 || v[5] || v[6] != 0x400 || v[7] || v[8] > UINT32_MAX ||
        (v[8] & 0x80000000) || v[9] > UINT32_MAX || (v[9] & 0x80000000))
        return fatal(s);
    if (injected) {
        if (!receipt_reason(v[0]) || v[4] || s->wakeups == UINT64_MAX)
            return fatal(s);
        s->halted = false;
        s->wakeups++;
        return FAT_COMMITTED;
    }
    if ((v[0] != 52 && v[0] != 1) || v[1] != s->resume_rip || v[2] != s->halt_flags || v[3] ||
        s->idle_exits == UINT64_MAX)
        return fatal(s);
    s->busy = true;
    if (!v[4] && !store(s, c, w, 0x4826, 1))
        return fatal(s);
    s->idle_exits++;
    s->busy = false;
    return FAT_COMMITTED;
}

// --- Folded from firmware_pause.cpp ---

static fat_result fatal(fpa_state *s) {
    s->failed = true;
    s->busy = false;
    return FAT_FATAL;
}

fat_result fpa_handle(fpa_state *s, firmware_memory *memory, bool exclusive, void *ctx,
                      bool (*read)(void *, uint32_t, uint64_t *), bool (*write)(void *, uint32_t, uint64_t),
                      fpa_trace *trace) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || s->failed || s->completed == UINT64_MAX || !memory || !read || !write)
        return FAT_REJECTED;
    /* Width checks precede narrowing; raw reason includes entry-failure flags. */
    static constexpr uint32_t fields[] = {0x4402, 0x681e, 0x440c, 0x6820, 0x4824, 0x6822, 0x681a,
                                          0x4016, 0x4408, 0x4002, 0x401e, 0x4012, 0x2802, 0x6800,
                                          0x6802, 0x6804, 0x2806, 0x6808, 0x4816, 0x0802};
    uint64_t v[sizeof fields / sizeof *fields];
    for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++)
        if (!read(ctx, fields[i], &v[i]))
            return FAT_REJECTED;
    fpa_trace t{};
    t.rip = v[1];
    t.length = v[2];
    t.flags = v[3];
    t.primary = v[9];
    t.secondary = v[10];
    if (trace)
        *trace = t;
    bool controls_ok = v[10] == 0xc2;
    /* Scaled execution uses a VMCS offset and executes RDTSC directly.
     * Admission follows the active controls, independently of the Guest profile. */
    controls_ok |= v[10] == (0xc2 | (1u << 25)) && (v[9] & ((1u << 12) | (1u << 3))) == (1u << 3);
    if (v[0] != 40 || v[2] != 2 || !(v[3] & 2) || (v[3] & ~UINT64_C(0x250ed7)) || v[4] > 2 ||
        (v[4] == 1 && !(v[3] & 0x200)) || v[5] || v[6] != 0x400 || v[7] || v[8] > UINT32_MAX ||
        (v[8] & UINT64_C(0x80000000)) || v[9] > UINT32_MAX || (v[9] & UINT64_C(0xc0000000)) != UINT64_C(0xc0000000) ||
        !controls_ok || v[11] > UINT32_MAX || !(v[11] & 0x200) || v[12] || v[18] > UINT32_MAX || v[19] > UINT16_MAX ||
        !canonical(v[1]) || v[1] > UINT64_MAX - 2 || !canonical(v[1] + 2))
        return FAT_REJECTED;
    /* An invalid IDT-vectoring field's payload is architecturally undefined.
     * Only its valid bit denotes an event; no event is injected or acknowledged. */
    fmm_memory m{};
    m.memory = memory;
    m.cr0 = v[13];
    m.cr3 = v[14];
    m.cr4 = v[15];
    m.efer = v[16];
    m.cs_base = v[17];
    m.cs_ar = static_cast<uint32_t>(v[18]);
    m.cs_selector = static_cast<uint16_t>(v[19]);
    uint8_t bytes[15];
    t.available = static_cast<unsigned>(fmm_fetch(&m, t.rip, bytes));
    for (unsigned i = 0; i < 2 && i < t.available; i++)
        t.bytes[i] = bytes[i];
    if (trace)
        *trace = t;
    if (t.available < 2 || bytes[0] != 0xf3 || bytes[1] != 0x90)
        return FAT_REJECTED;
    const uint64_t next = x86_flat_user_next_ip(m.cs_selector, m.cs_ar, t.rip + 2);
    return fpa_commit(s, true, t.flags, v[4], next, ctx, write);
}

fat_result fpa_commit(fpa_state *s, bool exclusive, uint64_t flags, uint64_t blocking, uint64_t next, void *ctx,
                      bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || s->failed || s->completed == UINT64_MAX || !write || !(flags & 2) || (flags & ~UINT64_C(0x250ed7)) ||
        blocking > 2 || (blocking == 1 && !(flags & 0x200)))
        return FAT_REJECTED;
    s->busy = true;
    if (!vmx_retire(flags, blocking, next, &s->failed, &s->busy, ctx, write))
        return fatal(s);
    s->busy = false;
    s->completed++;
    return FAT_COMMITTED;
}

/* The caller has already admitted a real-mode PAUSE exit on this VMCS. */
fat_result fpa_real_handle(fpa_state *s, firmware_memory *memory, bool exclusive, uint64_t rip, unsigned len,
                           void *ctx, bool (*read)(void *, uint32_t, uint64_t *),
                           bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive)
        return FAT_REJECTED;
    if (s && s->busy)
        return fatal(s);
    if (!s || s->failed || s->completed == UINT64_MAX || !memory || !read || !write)
        return FAT_REJECTED;
    uint64_t cs, base, flags, blocking, pending, event, vector;
    uint8_t bytes[2];
    if (len != 2 || rip > UINT16_MAX - 2 || !read(ctx, 0x0802, &cs) || cs > UINT16_MAX || !read(ctx, 0x6808, &base) ||
        base != cs * 16 || !read(ctx, 0x6820, &flags) || !(flags & 2) || (flags & ~UINT64_C(0x250ed7)) ||
        !read(ctx, 0x4824, &blocking) || blocking > 2 || (blocking == 1 && !(flags & 0x200)) ||
        !read(ctx, 0x6822, &pending) || pending || !read(ctx, 0x4016, &event) || event || !read(ctx, 0x4408, &vector) ||
        (vector & 0x80000000) || !fwm_read_ram(memory, base + rip, bytes, sizeof bytes) || bytes[0] != 0xf3 ||
        bytes[1] != 0x90)
        return FAT_REJECTED;
    return fpa_commit(s, true, flags, blocking, rip + len, ctx, write);
}
