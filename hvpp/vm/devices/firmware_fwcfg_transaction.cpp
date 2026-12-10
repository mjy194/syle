#include "../../../hv/firmware_fwcfg_target.h"
#include "../../../hv/arch/x86/vmx/io_instruction.h"
#include "../../../hv/firmware_fwcfg_transaction.h"

#ifdef FFC_RAMFB
namespace {

bool dma_owned(void *x, uint64_t a, uint64_t n) noexcept {
    auto *m = static_cast<fmm_memory *>(x);
    firmware_memory *f = m->memory;
    if (!n || a >= FWM_RAM_SIZE || n > FWM_RAM_SIZE - a)
        return false;
    for (uint64_t p = a / 4096; p <= (a + n - 1) / 4096; ++p)
        if (!fwm_owned_page(f, f->ram[p]))
            return false;
    return true;
}

bool dma_read(void *x, uint64_t a, void *b, unsigned n) noexcept {
    auto *m = static_cast<fmm_memory *>(x);
    return dma_owned(x, a, n) && fwm_read_ram(m->memory, a, b, n);
}

struct dma_context {
    const fmm_memory *m;
    uint64_t rip;
};

bool dma_guarded_write(void *x, uint64_t a, const void *b, unsigned n) noexcept {
    auto *c = static_cast<dma_context *>(x);
    fft_plan p{};
    return dma_owned(const_cast<fmm_memory *>(c->m), a, n) && fft_prepare(c->m, a, n, c->rip, &p) && p.gpa == a &&
           fwm_write_ram(c->m->memory, a, b, n);
}

bool dma_guarded_read(void *x, uint64_t a, void *b, unsigned n) noexcept {
    return dma_read(const_cast<fmm_memory *>(static_cast<dma_context *>(x)->m), a, b, n);
}

bool dma_guarded_owned(void *x, uint64_t a, uint64_t n) noexcept {
    return dma_owned(const_cast<fmm_memory *>(static_cast<dma_context *>(x)->m), a, n);
}

}  // namespace
#endif

bool fwc_apply(fwc_state *s, uint64_t g[15], const fmm_memory *m, const fwc_exit *e, bool exclusive, void *ctx,
               bool (*ram_write)(void *, uint8_t *, const uint8_t *, unsigned),
               bool (*wr)(void *, uint32_t, uint64_t)) {
    if (!s || s->failed || !exclusive)
        return false;
    /* Only the stream position can change during fw_cfg I/O, not its table storage. */
    const uint16_t saved_selector = s->stream.selector;
    const uint64_t saved_cursor = s->stream.cursor;
    s->stage = 0;
    if (!g || !m || !e || !wr || !ram_write || !s->stream.ready || e->length < 1 || e->length > 15 ||
        e->rip > UINT64_MAX - e->length || !(e->flags & 2u) || (e->flags & ~UINT64_C(0x3d7fd7)) ||
        (e->flags & UINT64_C(0x10500)) || e->blocking || e->pending_debug || e->dr7 != 0x400 || e->entry_event ||
        e->vectoring)
        goto fail;
    s->stage = 1;
    {
        uint8_t code[15]{};
        const unsigned n = static_cast<unsigned>(fmm_fetch(m, e->rip, code));
        frfb_state graphics = s->graphics;
        uint64_t rax = g[0], count = 0;
        const uint64_t di = g[5];
        bool rep = false;
        fft_plan target{};
        uint8_t data[64]{};
        s->stage = 2;
        if (e->qualification == UINT64_C(0x5110038)) {
            rep = true;
            if (!e->info_supported || ((e->info >> 7) & 7u) != 2u || e->length != 2 || n < 2 || code[0] != 0xf3 ||
                code[1] != 0x6c || static_cast<uint16_t>(g[3]) != 0x511u || e->es_base ||
                (e->es_ar & ~UINT32_C(0xc001)) != 0x92u || e->linear != di || g[2] > 64)
                goto fail;
            count = g[2];
            if (di > UINT64_MAX - count)
                goto fail;
            s->stage = 3;
            if (count && !fft_prepare(m, di, static_cast<unsigned>(count), e->rip, &target))
                goto fail;
            s->stage = 4;
            for (unsigned i = 0; i < count; ++i) {
                uint64_t value = 0;
                if (!ffc_io(&s->stream, 0x511, 1, true, &value))
                    goto fail;
                data[i] = static_cast<uint8_t>(value);
            }
        } else {
            if (!vmx_scalar_io_encoding(e->qualification, e->length, code, n) ||
                (!(e->qualification & 64u) && static_cast<uint16_t>(g[3]) != static_cast<uint16_t>(e->qualification >> 16)))
                goto fail;
#ifdef FFC_RAMFB
            const uint16_t port = static_cast<uint16_t>(e->qualification >> 16);
            if (port == 0x514 || port == 0x518) {
                dma_context c{m, e->rip};
                const unsigned size = static_cast<unsigned>(e->qualification & 7u);
                if (size != 3 || !frfb_io(&graphics, &s->stream, port, 4, (e->qualification & 8u) != 0, &rax, &c,
                                          dma_guarded_read, dma_guarded_write, dma_guarded_owned))
                    goto fail;
            } else
#endif
                if (!ffc_exit(&s->stream, e->qualification, &rax))
                goto fail;
        }
        s->stage = 5;
        if (rep && count && !ram_write(ctx, target.bytes, data, static_cast<unsigned>(count)))
            goto fail;
        s->stage = 6;
        if (!wr(ctx, 0x681e, e->rip + e->length))
            goto fail;
        s->stage = 7;
        s->graphics = graphics;
        if (rep) {
            g[2] = 0;
            g[5] = di + count;
        } else {
            g[0] = rax;
        }
        return true;
    }
fail:
    s->stream.selector = saved_selector;
    s->stream.cursor = saved_cursor;
    s->failed = true;
    return false;
}

// --- Folded from firmware_fwcfg_target.cpp ---
namespace {

/* Caller already proved this walk via fmm_translate. Repeat only to collect
 * table ownership, under the same frozen snapshot, never to relax admission. */
bool disjoint_tables(const fmm_memory *m, uint64_t va, uint64_t target, uint64_t target_token) noexcept {
    uint64_t table = m->cr3 & UINT64_C(0xfffff000);
    for (unsigned level = 0; level < 4; ++level) {
        if (table > FWM_RAM_SIZE - 4096 || table == (target & ~UINT64_C(4095)))
            return false;
        const uint64_t token = m->memory->ram[table / 4096];
        if (!fwm_owned_page(m->memory, token) || token == target_token)
            return false;
        uint8_t bytes[8]{};
        uint64_t entry = 0;
        if (!fwm_read_ram(m->memory, table + ((va >> (39 - 9 * level)) & 511u) * 8, bytes, 8))
            return false;
        for (unsigned i = 0; i < 8; ++i)
            entry |= static_cast<uint64_t>(bytes[i]) << (i * 8);
        if (level == 3 || ((entry & 128u) && level == 2))
            return true;
        table = entry & UINT64_C(0xfffff000);
    }
    return false;
}

}  // namespace

bool fft_prepare(const fmm_memory *m, uint64_t va, unsigned count, uint64_t rip, fft_plan *out) {
    if (!out || !count || count > 64 || (va & 4095u) + count > 4096 || va > UINT64_MAX - (count - 1))
        return false;
    uint64_t base = 0;
    if (!fmm_translate(m, va, FMM_WRITE, &base) || base >= FWM_RAM_SIZE || count > FWM_RAM_SIZE - base ||
        (base & 4095u) + count > 4096)
        return false;
    for (unsigned i = 1; i < count; ++i) {
        uint64_t p = 0;
        if (!fmm_translate(m, va + i, FMM_WRITE, &p) || p != base + i)
            return false;
    }
    const uint64_t token = m->memory->ram[base / 4096];
    if (!fwm_owned_page(m->memory, token) || !disjoint_tables(m, va, base, token))
        return false;
    /* REP INSB admission supplies the two-byte instruction start. Safely
     * fetch both bytes before checking their backing pages and walk paths. */
    uint8_t instruction[15]{};
    if (rip == UINT64_MAX || fmm_fetch(m, rip, instruction) < 2)
        return false;
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t source = 0;
        if (!fmm_translate(m, rip + i, FMM_EXEC, &source) ||
            (source & ~UINT64_C(4095)) == (base & ~UINT64_C(4095)) || !disjoint_tables(m, rip + i, base, token))
            return false;
        uint64_t source_token = 0;
        if (source < FWM_RAM_SIZE) {
            source_token = m->memory->ram[source / 4096];
        } else {
            const uint64_t index = (source - m->memory->layout.vars.base) / 4096;
            if (index >= m->memory->flash_pages || index >= FWM_FLASH_PAGES)
                return false;
            source_token = m->memory->flash[index];
        }
        if (!fwm_owned_page(m->memory, source_token) || source_token == token)
            return false;
    }
    auto *bytes = static_cast<uint8_t *>(m->memory->owner.map(m->memory->owner.context, token));
    if (!bytes || (reinterpret_cast<uintptr_t>(bytes) & 4095u))
        return false;
    *out = fft_plan{bytes + (base & 4095u), base, count};
    return true;
}
