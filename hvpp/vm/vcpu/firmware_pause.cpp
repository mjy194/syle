#include "../../../hv/firmware_pause.h"
#include "../../../hv/arch/x86/code_segment.h"
#include "../../../hv/arch/x86/vmx/retire.h"
#include "idle_pol.hpp"

static bool canonical(uint64_t a) { return syle::idle_pol::canonical(a); }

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
