#include "../../../hv/firmware_vars_rom.h"
#include "../../../hv/guest_mmio_mov.h"
#include "../../../hv/firmware_code_rom.h"

namespace {

constexpr unsigned kRegMap[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};

constexpr bool layout_ok(const firmware_memory *f) noexcept {
    return f && f->layout.ram.base == 0 && f->layout.ram.size == FWM_RAM_SIZE &&
           f->layout.vars.base == UINT64_C(0xffc00000) && f->layout.vars.size == 540672 &&
           f->layout.code.base == UINT64_C(0xffc84000) && f->layout.code.size == 3653632;
}

}  // namespace

bool fvr_init(fvr_state *s, const firmware_memory *f) {
    if (!s || s->ready || s->failed || s->address || s->original || s->stage || !layout_ok(f))
        return false;
    for (unsigned i = 0; i < 65536; ++i) {
        uint8_t v = 0;
        const uint64_t address = f->layout.vars.base + i;
        if (!fmm_read_vars_byte(f, address, &v))
            return false;
        if (v != 0 && v != 0x50 && v != 0x70) {
            *s = fvr_state{};
            s->address = address;
            s->original = v;
            s->ready = true;
            return true;
        }
    }
    return false;
}

bool fvr_probe(fvr_state *s, const firmware_memory *f, uint64_t gpa, unsigned width, uint64_t value) {
    if (!s || !s->ready || s->failed || !layout_ok(f) || width != 1 || gpa != s->address ||
        s->address < f->layout.vars.base || s->address - f->layout.vars.base >= 65536 || s->original == 0 ||
        s->original == 0x50 || s->original == 0x70 || s->stage > 1 || value != (s->stage ? 0x70u : 0x50u))
        return false;
    uint8_t original = 0;
    if (!fmm_read_vars_byte(f, gpa, &original) || original != s->original)
        return false;
    s->stage++;
    return true;
}

fat_result fvr_mmio_traced(fvr_state *s, uint64_t g[15], const fmm_memory *m, const fat_exit *e, bool exclusive,
                           void *ctx, bool (*write)(void *, uint32_t, uint64_t), fvr_trace *t) {
    if (t)
        *t = fvr_trace{};
    if (!s || !s->ready || s->failed || !g || !m || !e || !write || !exclusive || e->ds_base || e->es_base ||
        e->ss_base || e->vectoring || e->entry_event || e->blocking || e->pending_debug || !(e->rflags & 2u) ||
        (e->rflags & ~UINT64_C(0x250ed7)) || e->dr7 != 0x400)
        return FAT_REJECTED;
    if (t)
        t->stage = 1;
    uint64_t regs[16]{};
    for (unsigned i = 0; i < 16; ++i)
        regs[i] = i == 4 ? e->rsp : g[kRegMap[i]];
    uint8_t bytes[15]{};
    const size_t available = fmm_fetch(m, e->rip, bytes);
    guest_mmio_mov plan{};
    if (t) {
        t->available = static_cast<unsigned>(available);
        t->stage = 2;
    }
    if (!available || !guest_mmio_mov_decode(bytes, available, e->rip, regs, &plan))
        return FAT_REJECTED;
    if (t) {
        t->stage = 3;
        t->width = plan.width;
        t->write = plan.write;
        t->linear = plan.linear;
        t->value = plan.store_value;
    }
    if (!plan.write || plan.width != 1 ||
        !fmm_validate_vars_write(m, plan.linear, plan.width, e->reason, e->qualification, e->linear, e->physical,
                                 e->vectoring))
        return FAT_REJECTED;
    if (t)
        t->stage = 4;
    fvr_state staged = *s;
    if (!fvr_probe(&staged, m->memory, e->physical, plan.width, plan.store_value))
        return FAT_REJECTED;
    if (t)
        t->stage = 5;
    if (((e->rflags & (UINT64_C(1) << 16)) && !write(ctx, 0x6820, e->rflags & ~(UINT64_C(1) << 16))) ||
        !write(ctx, 0x681e, plan.next_rip)) {
        s->failed = true;
        return FAT_FATAL;
    }
    *s = staged;
    if (t)
        t->stage = 6;
    return FAT_COMMITTED;
}

fat_result fvr_mmio(fvr_state *s, uint64_t g[15], const fmm_memory *m, const fat_exit *e, bool exclusive, void *ctx,
                    bool (*write)(void *, uint32_t, uint64_t)) {
    return fvr_mmio_traced(s, g, m, e, exclusive, ctx, write, nullptr);
}

// --- Folded from firmware_code_rom.cpp ---
namespace {


}  // namespace

bool fcode_init(fcode_state *s, const firmware_memory *f) {
    if (!s || s->ready || s->failed || s->address || s->original || s->stage)
        return false;
    uint64_t address = 0;
    uint8_t original = 0;
    if (!fmm_code_probe_candidate(f, &address, &original))
        return false;
    *s = fcode_state{};
    s->address = address;
    s->original = original;
    s->ready = true;
    return true;
}

fat_result fcode_mmio(fcode_state *s, const uint64_t g[15], const fmm_memory *m, const fat_exit *e, bool exclusive,
                      void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || !s->ready || s->failed || s->stage > 1 || !g || !m || !e || !write || !exclusive ||
        s->address < UINT64_C(0xffc84000) || s->address - UINT64_C(0xffc84000) >= 65536 || s->original == 0 ||
        s->original == 0x50 || s->original == 0x70 || e->ds_base || e->es_base || e->ss_base || e->vectoring ||
        e->entry_event || e->blocking || e->pending_debug || !(e->rflags & 2) ||
        (e->rflags & ~UINT64_C(0x250ed7)) || e->dr7 != 0x400)
        return FAT_REJECTED;
    uint64_t regs[16]{};
    for (unsigned i = 0; i < 16; ++i)
        regs[i] = i == 4 ? e->rsp : g[kRegMap[i]];
    uint8_t bytes[15]{};
    const size_t available = fmm_fetch(m, e->rip, bytes);
    guest_mmio_mov plan{};
    if (!available || !guest_mmio_mov_decode(bytes, available, e->rip, regs, &plan) || !plan.write || plan.width != 1 ||
        plan.store_value != (s->stage ? 0x70u : 0x50u) || e->physical != s->address ||
        !fmm_validate_code_write(m, plan.linear, plan.width, e->reason, e->qualification, e->linear, e->physical,
                                 e->vectoring))
        return FAT_REJECTED;
    uint8_t original = 0;
    if (!fmm_read_code_byte(m->memory, s->address, &original) || original != s->original)
        return FAT_REJECTED;
    if (((e->rflags & (UINT64_C(1) << 16)) && !write(ctx, 0x6820, e->rflags & ~(UINT64_C(1) << 16))) ||
        !write(ctx, 0x681e, plan.next_rip)) {
        s->failed = true;
        return FAT_FATAL;
    }
    s->stage++;
    return FAT_COMMITTED;
}
