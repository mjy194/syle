#include "../../../hv/firmware_vars_dirty.h"
#include "../../../hv/guest_mmio_mov.h"
#include "../../../hv/firmware_vars_dirty_transaction.h"

namespace {

constexpr unsigned kRegsMap[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};

constexpr uint64_t little(const uint8_t *p) noexcept {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(p[i]) << (i * 8);
    return v;
}

bool walk(const fmm_memory *m, uint64_t va, fvd_entry *out, unsigned *count, bool data) noexcept {
    uint64_t table = m->cr3 & UINT64_C(0xfffff000);
    *count = 0;
    for (unsigned level = 0; level < 4; ++level) {
        if (table > FWM_RAM_SIZE - 4096)
            return false;
        const uint64_t token = m->memory->ram[table / 4096];
        if (!fwm_owned_page(m->memory, token))
            return false;
        for (unsigned i = 0; i < level; ++i)
            if (token == out[i].token)
                return false;
        const uint64_t address = table + ((va >> (39 - 9 * level)) & 511u) * 8;
        uint8_t bytes[8]{};
        if (!fwm_read_ram(m->memory, address, bytes, 8))
            return false;
        const uint64_t value = little(bytes);
        out[(*count)++] = fvd_entry{address, value, token};
        if ((value & 0x21u) != 0x21u || (value & UINT64_C(0xffffffff00000000)) || ((value & 128u) && level < 2))
            return false;
        if (data && ((value & 0x27u) != 0x23u))
            return false;
        if (level == 3 || ((value & 128u) && level == 2)) {
            if (level == 2 && (value & UINT64_C(0x1fe000)))
                return false;
            return !data || level == 2;
        }
        table = value & UINT64_C(0xfffff000);
    }
    return false;
}

bool ram_pointer(firmware_memory *f, uint64_t gpa, uint64_t **pointer, uint64_t *token) noexcept {
    if (!f || !f->prepared || f->quarantined || !f->owner.map || gpa >= FWM_RAM_SIZE || (gpa & 7u) ||
        f->eptp != (f->tables[0] | 0x1eu))
        return false;
    const uint64_t t = f->ram[gpa / 4096];
    if (!fwm_owned_page(f, t))
        return false;
    for (unsigned i = 0; i < FWM_RAM_PAGES; ++i)
        if (i != gpa / 4096 && f->ram[i] == t)
            return false;
    for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i)
        if (f->flash[i] == t)
            return false;
    for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i)
        if (f->tables[i] == t)
            return false;
    const unsigned slots[4] = {0, 1, 2, 4 + static_cast<unsigned>(gpa >> 21)};
    static constexpr unsigned shift[4] = {39, 30, 21, 12};
    for (unsigned level = 0; level < 4; ++level) {
        const uint64_t pa = f->tables[slots[level]];
        if (!fwm_owned_page(f, pa))
            return false;
        for (unsigned i = 0; i < level; ++i)
            if (pa == f->tables[slots[i]])
                return false;
        const auto *p = static_cast<const uint8_t *>(f->owner.map(f->owner.context, pa));
        if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
            return false;
        const uint64_t value = little(p + ((gpa >> shift[level]) & 511u) * 8);
        if (value != (level == 3 ? (t | 7u | fwm_leaf_type(f, gpa)) : (f->tables[slots[level + 1]] | 7u)))
            return false;
    }
    auto *p = static_cast<uint8_t *>(f->owner.map(f->owner.context, t));
    if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
        return false;
    *pointer = reinterpret_cast<uint64_t *>(p + (gpa & 4095u));
    *token = t;
    return true;
}

bool source_token(const firmware_memory *f, uint64_t gpa, uint64_t *out) noexcept {
    if (gpa < FWM_RAM_SIZE) {
        *out = f->ram[gpa / 4096];
    } else {
        if (!fwl_contains(&f->layout.code, gpa, 1) || gpa < f->layout.vars.base)
            return false;
        const uint64_t i = (gpa - f->layout.vars.base) / 4096;
        if (i >= f->flash_pages || i >= FWM_FLASH_PAGES)
            return false;
        *out = f->flash[i];
    }
    return fwm_owned_page(f, *out);
}

constexpr bool same_mode(const fmm_memory *a, const fmm_memory *b) noexcept {
    return a->memory == b->memory && a->cr0 == b->cr0 && a->cr3 == b->cr3 && a->cr4 == b->cr4 && a->efer == b->efer &&
           a->cs_base == b->cs_base && a->cs_ar == b->cs_ar && a->cs_selector == b->cs_selector &&
           a->advanced_ept_info == b->advanced_ept_info;
}

constexpr bool same_region(const fwl_region *a, const fwl_region *b) noexcept {
    return a->base == b->base && a->size == b->size && a->kind == b->kind && a->read == b->read &&
           a->write == b->write && a->execute == b->execute;
}

constexpr bool same_exit(const fat_exit *a, const fat_exit *b) noexcept {
    return a->rip == b->rip && a->rsp == b->rsp && a->qualification == b->qualification && a->linear == b->linear &&
           a->physical == b->physical && a->ds_base == b->ds_base && a->es_base == b->es_base &&
           a->ss_base == b->ss_base && a->rflags == b->rflags && a->blocking == b->blocking &&
           a->pending_debug == b->pending_debug && a->dr7 == b->dr7 && a->reason == b->reason &&
           a->vectoring == b->vectoring && a->entry_event == b->entry_event;
}

}  // namespace

bool fvd_capture(const fmm_memory *m, const fat_exit *e, const uint64_t g[15], const fvr_state *s, fvd_plan *out) {
    if (!m || !m->memory || !e || !g || !s || !out || !m->advanced_ept_info || e->qualification != 0x58a ||
        e->reason != 48 || e->ds_base || e->es_base || e->ss_base || e->blocking || e->pending_debug || e->vectoring ||
        e->entry_event || e->dr7 != 0x400 || !(e->rflags & 2u) || (e->rflags & ~UINT64_C(0x250ed7)))
        return false;
    fvd_plan p{};
    p.live_memory = m;
    p.live_exit = e;
    p.live_gpr = g;
    p.live_probe = s;
    p.memory = *m;
    p.exit = *e;
    p.probe = *s;
    p.owner = m->memory->owner;
    p.layout = m->memory->layout;
    p.eptp = m->memory->eptp;
    uint64_t regs[16]{};
    for (unsigned i = 0; i < 15; ++i)
        p.gpr[i] = g[i];
    for (unsigned i = 0; i < 16; ++i)
        regs[i] = i == 4 ? e->rsp : g[kRegsMap[i]];
    uint8_t bytes[15]{};
    const size_t n = fmm_fetch(m, e->rip, bytes);
    guest_mmio_mov mov{};
    if (!n || !guest_mmio_mov_decode(bytes, n, e->rip, regs, &mov) || !mov.write || mov.width != 1 ||
        mov.linear != e->linear)
        return false;
    uint64_t physical = 0;
    if (!fmm_translate(m, mov.linear, FMM_READ, &physical) || physical != e->physical)
        return false;
    fvr_state staged = *s;
    if (!fvr_probe(&staged, m->memory, physical, 1, mov.store_value))
        return false;
    unsigned count = 0;
    fvd_entry data[4]{};
    if (!walk(m, mov.linear, data, &count, true) || count != 3)
        return false;
    for (unsigned i = 0; i < 3; ++i)
        p.data[i] = data[i];
    if (!ram_pointer(m->memory, p.data[2].gpa, &p.leaf_pointer, &p.leaf_token))
        return false;
    p.length = mov.length;
    for (unsigned i = 0; i < mov.length; ++i) {
        p.instruction[i] = bytes[i];
        uint64_t src = 0;
        if (!fmm_translate(m, e->rip + i, FMM_EXEC, &src) || !source_token(m->memory, src, &p.source_tokens[i]) ||
            p.source_tokens[i] == p.leaf_token)
            return false;
        fvd_entry entries[4]{};
        if (!walk(m, e->rip + i, entries, &count, false))
            return false;
        for (unsigned j = 0; j < count; ++j) {
            if (entries[j].gpa == p.data[2].gpa)
                return false; /* reject ambiguous source-leaf role */
            if (entries[j].token == p.leaf_token &&
                ((entries[j].gpa & ~UINT64_C(4095)) != (p.data[2].gpa & ~UINT64_C(4095))))
                return false;
            if (p.source_count >= 60)
                return false;
            p.source[p.source_count++] = entries[j];
        }
    }
    p.transaction = fwd_plan{p.data[2].gpa, p.data[2].value, e->rip, mov.next_rip, e->rflags};
    *out = p;
    return true;
}

bool fvd_validate(const fvd_plan *p, bool after) {
    if (!p || !p->live_memory || !p->live_exit || !p->live_gpr || !p->live_probe ||
        !same_mode(&p->memory, p->live_memory) || !same_exit(&p->exit, p->live_exit))
        return false;
    const fvr_state *s = p->live_probe;
    if (s->address != p->probe.address || s->original != p->probe.original || s->stage != p->probe.stage ||
        s->ready != p->probe.ready || s->failed != p->probe.failed)
        return false;
    for (unsigned i = 0; i < 15; ++i)
        if (p->gpr[i] != p->live_gpr[i])
            return false;
    const firmware_memory *f = p->live_memory->memory;
    if (f->owner.context != p->owner.context || f->owner.map != p->owner.map ||
        f->owner.allocate != p->owner.allocate || f->owner.release != p->owner.release ||
        f->owner.writeback != p->owner.writeback || f->eptp != p->eptp || !same_region(&f->layout.ram, &p->layout.ram) ||
        !same_region(&f->layout.vars, &p->layout.vars) || !same_region(&f->layout.code, &p->layout.code) ||
        f->layout.reset_linear != p->layout.reset_linear ||
        f->layout.reset_code_offset != p->layout.reset_code_offset)
        return false;
    fvd_plan now{};
    if (!fvd_capture(p->live_memory, p->live_exit, p->live_gpr, p->live_probe, &now) ||
        now.leaf_pointer != p->leaf_pointer || now.leaf_token != p->leaf_token || now.length != p->length ||
        now.source_count != p->source_count)
        return false;
    if (now.transaction.leaf_entry_gpa != p->transaction.leaf_entry_gpa ||
        now.transaction.leaf_value != (p->transaction.leaf_value | (after ? 0x40u : 0u)) ||
        now.transaction.rip != p->transaction.rip || now.transaction.next_rip != p->transaction.next_rip ||
        now.transaction.rflags != p->transaction.rflags)
        return false;
    for (unsigned i = 0; i < 3; ++i)
        if (now.data[i].gpa != p->data[i].gpa || now.data[i].token != p->data[i].token ||
            now.data[i].value != (p->data[i].value | ((after && i == 2) ? 0x40u : 0u)))
            return false;
    for (unsigned i = 0; i < p->length; ++i)
        if (now.instruction[i] != p->instruction[i] || now.source_tokens[i] != p->source_tokens[i])
            return false;
    for (unsigned i = 0; i < p->source_count; ++i)
        if (now.source[i].gpa != p->source[i].gpa || now.source[i].token != p->source[i].token ||
            now.source[i].value != p->source[i].value)
            return false;
    return !after ||
           fmm_validate_vars_write(p->live_memory, p->exit.linear, 1, 48, 0x58a, p->exit.linear, p->exit.physical, 0);
}

fwd_cas_result fvd_compare_set(const fvd_plan *p, void *ctx,
                               fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t)) {
    if (!p || !cas || (p->transaction.leaf_value & 0x40u) || !fvd_validate(p, false))
        return FWD_CAS_CONFLICT;
    return cas(ctx, p->leaf_pointer, p->transaction.leaf_value, p->transaction.leaf_value | 0x40u);
}

// --- Folded from firmware_vars_dirty_transaction.cpp ---
namespace {

bool capture(void *x, fwd_plan *out) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    if (!fvd_validate(&s->plan, false))
        return false;
    *out = s->plan.transaction;
    return true;
}

constexpr bool bind_plan(const fwd_plan *a, const fwd_plan *b) noexcept {
    return a->leaf_entry_gpa == b->leaf_entry_gpa && a->leaf_value == b->leaf_value && a->rip == b->rip &&
           a->next_rip == b->next_rip && a->rflags == b->rflags;
}

bool validate(void *x, const fwd_plan *p, bool after) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return bind_plan(p, &s->plan.transaction) && fvd_validate(&s->plan, after);
}

fwd_cas_result compare(void *x, uint64_t address, uint64_t old_val, uint64_t desired) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    if (address != s->plan.transaction.leaf_entry_gpa || old_val != s->plan.transaction.leaf_value ||
        desired != (old_val | 0x40u))
        return FWD_CAS_CONFLICT;
    return fvd_compare_set(&s->plan, s->callback_context, s->cas);
}

bool sample(void *x) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return s->sample(s->callback_context);
}

bool write_vm(void *x, uint32_t field, uint64_t value) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return s->write(s->callback_context, field, value);
}

}  // namespace

fat_result fvdt_apply(fvdt_state *s, fvr_state *vars, uint64_t g[15], const fmm_memory *m, const fat_exit *e,
                      bool exclusive, bool c2, void *ctx, bool (*sample_fn)(void *),
                      fwd_cas_result (*cas_fn)(void *, uint64_t *, uint64_t, uint64_t),
                      bool (*write_fn)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || !vars)
        return FAT_REJECTED;
    if (s->transaction.failed) {
        vars->failed = true;
        return FAT_FATAL;
    }
    if (s->transaction.consumed || vars->failed || !c2 || !sample_fn || !cas_fn || !write_fn)
        return FAT_REJECTED;
    if (!fvd_capture(m, e, g, vars, &s->plan) || (s->plan.transaction.leaf_value & 0x40u))
        return FAT_REJECTED;
    s->staged = *vars;
    if (!fvr_probe(&s->staged, m->memory, vars->address, 1, vars->stage ? 0x70u : 0x50u))
        return FAT_REJECTED;
    s->callback_context = ctx;
    s->sample = sample_fn;
    s->cas = cas_fn;
    s->write = write_fn;
    const fwd_ops ops{capture, validate, compare, sample, write_vm};
    if (!fwd_apply(&s->transaction, true, true, s, &ops)) {
        vars->failed = true;
        return FAT_FATAL;
    }
    *vars = s->staged;
    return FAT_COMMITTED;
}
