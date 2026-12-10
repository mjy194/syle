// Unified firmware APIC accessed/dirty-bit CAS and transaction engine.
#include <cstdint>
#include "../../../hv/firmware_mmio_memory.h"
#include "../../../hv/firmware_apic_accessed.h"
#include "../../../hv/guest_mmio_mov.h"
#include "../../../hv/firmware_apic_accessed_transaction.h"
#include "../../../hv/firmware_apic_svr_dirty.h"
#include "../../../hv/firmware_apic_svr_dirty_transaction.h"




namespace syle::irq_detail {

    inline constexpr unsigned kRegsMap[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};

    inline constexpr uint64_t little(const uint8_t *p) noexcept {
        uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(p[i]) << (i * 8);
        return v;
    }

    template <typename Entry, bool RequireAccessedOnData>
    inline bool walk_apic_pt(const fmm_memory *m, uint64_t va, Entry *out, unsigned *count, bool data) noexcept {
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
            out[(*count)++] = Entry{address, value, token};
            if constexpr (RequireAccessedOnData) {
                if ((value & 0x21u) != 0x21u || (value & UINT64_C(0xffffffff00000000)) ||
                    ((value & 128u) && level < 2))
                    return false;
                if (data && ((value & 0x27u) != 0x23u))
                    return false;
            } else {
                if ((value & (data ? 1u : 0x21u)) != (data ? 1u : 0x21u) ||
                    (value & UINT64_C(0xffffffff00000000)) || ((value & 128u) && level < 2))
                    return false;
                if (data && level < 2 && ((value & 0x27u) != 0x23u))
                    return false;
                if (data && level == 2 && ((value & 0x47u) != 3u))
                    return false;
            }
            if (level == 3 || ((value & 128u) && level == 2)) {
                if (level == 2 && (value & UINT64_C(0x1fe000)))
                    return false;
                return !data || level == 2;
            }
            table = value & UINT64_C(0xfffff000);
        }
        return false;
    }

    inline bool ram_pointer(firmware_memory *f, uint64_t gpa, uint64_t **pointer, uint64_t *token) noexcept {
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

    inline bool source_token(const firmware_memory *f, uint64_t gpa, uint64_t *out) noexcept {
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

    inline bool hole(firmware_memory *f) noexcept {
        if (!f || !f->prepared || f->quarantined || !f->owner.map || f->eptp != (f->tables[0] | 0x1eu))
            return false;
        static constexpr unsigned slots[3] = {0, 1, 3};
        static constexpr unsigned indices[3] = {0, 3, 503};
        for (unsigned level = 0; level < 3; ++level) {
            const uint64_t token = f->tables[slots[level]];
            if (!fwm_owned_page(f, token))
                return false;
            const auto *p = static_cast<const uint8_t *>(f->owner.map(f->owner.context, token));
            if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
                return false;
            if (little(p + indices[level] * 8) != (level == 2 ? UINT64_C(0) : (f->tables[slots[level + 1]] | 7u)))
                return false;
        }
        return true;
    }

}  // namespace syle::irq_detail


// --- Folded from firmware_apic_accessed.cpp ---
namespace {

using syle::irq_detail::hole;
using syle::irq_detail::kRegsMap;
using syle::irq_detail::ram_pointer;
using syle::irq_detail::source_token;

bool walk(const fmm_memory *m, uint64_t va, faa_entry *out, unsigned *count, bool data) noexcept {
    return syle::irq_detail::walk_apic_pt<faa_entry, false>(m, va, out, count, data);
}

bool capture(const fmm_memory *m, const fat_exit *e, const uint64_t g[15], const fct_state *s, uint32_t ecx,
             uint32_t edx, faa_plan *out, bool after) noexcept {
    if (!m || !m->memory || !e || !g || !s || !out || !m->advanced_ept_info || e->qualification != 0x581 ||
        e->reason != 48 || e->linear != UINT64_C(0xfee00020) || e->physical != e->linear || !(edx & (1u << 9)) ||
        (ecx & (1u << 21)) || s->failed || !s->clock.timer.ready || s->clock.timer.terminal || !fag_valid(&s->device) ||
        e->ds_base || e->es_base || e->ss_base || e->blocking || e->pending_debug || e->vectoring || e->entry_event ||
        e->dr7 != 0x400 || !(e->rflags & 2u) || (e->rflags & ~UINT64_C(0x250ed7)))
        return false;
    faa_plan p{};
    p.live_memory = m;
    p.live_exit = e;
    p.live_gpr = g;
    p.live_apic = s;
    p.memory = *m;
    p.exit = *e;
    p.owner = m->memory->owner;
    p.layout = m->memory->layout;
    p.eptp = m->memory->eptp;
    p.ecx = ecx;
    p.edx = edx;
    const auto *raw = reinterpret_cast<const uint8_t *>(&s->device);
    for (unsigned i = 0; i < sizeof(s->device); ++i)
        p.device_bytes[i] = raw[i];
    uint64_t regs[16]{};
    for (unsigned i = 0; i < 15; ++i)
        p.gpr[i] = g[i];
    for (unsigned i = 0; i < 16; ++i)
        regs[i] = i == 4 ? e->rsp : g[kRegsMap[i]];
    uint8_t bytes[15]{};
    const size_t n = fmm_fetch(m, e->rip, bytes);
    guest_mmio_mov mov{};
    if (n < 2 || bytes[0] != 0x8b || bytes[1] != 0x01 || !guest_mmio_mov_decode(bytes, n, e->rip, regs, &mov) ||
        mov.write || mov.width != 4 || mov.reg != 0 || mov.length != 2 || mov.linear != e->linear)
        return false;
    fag_state staged = s->device;
    uint32_t value = 0;
    if (!fag_mmio(&staged, 0x20, 4, false, &value) || !guest_mmio_mov_load_value(&mov, g[0], value, &p.new_rax))
        return false;
    unsigned count = 0;
    faa_entry data[4]{};
    if (!walk(m, mov.linear, data, &count, true) || count != 3 ||
        data[2].value != (after ? UINT64_C(0xfee000a3) : UINT64_C(0xfee00083)))
        return false;
    const uint64_t physical = (data[2].value & UINT64_C(0xffe00000)) | (mov.linear & 0x1fffffu);
    if (physical != e->physical || !hole(m->memory))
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
        faa_entry entries[4]{};
        if (!walk(m, e->rip + i, entries, &count, false))
            return false;
        for (unsigned j = 0; j < count; ++j) {
            if (entries[j].gpa == p.data[2].gpa)
                return false;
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

bool faa_capture(const fmm_memory *m, const fat_exit *e, const uint64_t g[15], const fct_state *s, uint32_t ecx,
                 uint32_t edx, faa_plan *out) {
    return capture(m, e, g, s, ecx, edx, out, false);
}

bool faa_validate(const faa_plan *p, bool after) {
    if (!p || !p->live_memory || !p->live_exit || !p->live_gpr || !p->live_apic ||
        !same_mode(&p->memory, p->live_memory) || !same_exit(&p->exit, p->live_exit))
        return false;
    if (p->live_apic->failed || p->live_apic->clock.timer.terminal)
        return false;
    const auto *raw = reinterpret_cast<const uint8_t *>(&p->live_apic->device);
    for (unsigned i = 0; i < sizeof(p->device_bytes); ++i)
        if (raw[i] != p->device_bytes[i])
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
    faa_plan now{};
    if (!capture(p->live_memory, p->live_exit, p->live_gpr, p->live_apic, p->ecx, p->edx, &now, after) ||
        now.leaf_pointer != p->leaf_pointer || now.leaf_token != p->leaf_token || now.length != p->length ||
        now.source_count != p->source_count || now.new_rax != p->new_rax)
        return false;
    if (now.transaction.leaf_entry_gpa != p->transaction.leaf_entry_gpa ||
        now.transaction.leaf_value != (p->transaction.leaf_value | (after ? 0x20u : 0u)) ||
        now.transaction.rip != p->transaction.rip || now.transaction.next_rip != p->transaction.next_rip ||
        now.transaction.rflags != p->transaction.rflags)
        return false;
    for (unsigned i = 0; i < 3; ++i)
        if (now.data[i].gpa != p->data[i].gpa || now.data[i].token != p->data[i].token ||
            now.data[i].value != (p->data[i].value | ((after && i == 2) ? 0x20u : 0u)))
            return false;
    for (unsigned i = 0; i < p->length; ++i)
        if (now.instruction[i] != p->instruction[i] || now.source_tokens[i] != p->source_tokens[i])
            return false;
    for (unsigned i = 0; i < p->source_count; ++i)
        if (now.source[i].gpa != p->source[i].gpa || now.source[i].token != p->source[i].token ||
            now.source[i].value != p->source[i].value)
            return false;
    return !after || fmm_validate(p->live_memory, p->exit.linear, 4, false, 48, 0x581, p->exit.linear, p->exit.physical,
                                  0, UINT64_C(0xfee00020), 4);
}

fwd_cas_result faa_compare_set(const faa_plan *p, void *ctx,
                               fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t)) {
    if (!p || !cas || (p->transaction.leaf_value & 0x20u) || !faa_validate(p, false))
        return FWD_CAS_CONFLICT;
    return cas(ctx, p->leaf_pointer, p->transaction.leaf_value, p->transaction.leaf_value | 0x20u);
}

// --- Folded from firmware_apic_accessed_transaction.cpp ---
fat_result faat_apply(faat_state *s, fct_state *a, uint64_t g[15], const fmm_memory *m, const fat_exit *e, uint32_t ecx,
                      uint32_t edx, bool exclusive, bool c2, void *ctx, bool (*sample)(void *),
                      fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t),
                      bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || !a)
        return FAT_REJECTED;
    if (s->failed) {
        a->failed = true;
        a->clock.timer.terminal = true;
        return FAT_FATAL;
    }
    if (s->consumed || a->failed || a->clock.timer.terminal || !c2 || !sample || !cas || !write)
        return FAT_REJECTED;
    if (!faa_capture(m, e, g, a, ecx, edx, &s->plan))
        return FAT_REJECTED;
    s->consumed = true;
    if (!faa_validate(&s->plan, false) || !sample(ctx))
        goto fail;
    if (faa_compare_set(&s->plan, ctx, cas) != FWD_CAS_OK)
        goto fail;
    s->accessed_known = true;
    if (!faa_validate(&s->plan, true) || !sample(ctx) || !faa_validate(&s->plan, true) ||
        ((e->rflags & 0x10000u) && !write(ctx, 0x6820, e->rflags & ~UINT64_C(0x10000))) ||
        !write(ctx, 0x681e, s->plan.transaction.next_rip))
        goto fail;
    g[0] = s->plan.new_rax;
    s->complete = true;
    return FAT_COMMITTED;
fail:
    s->failed = true;
    a->failed = true;
    a->clock.timer.terminal = true;
    return FAT_FATAL;
}

// --- Folded from firmware_apic_svr_dirty.cpp ---
namespace {

using syle::irq_detail::hole;
using syle::irq_detail::kRegsMap;
using syle::irq_detail::ram_pointer;
using syle::irq_detail::source_token;

bool walk(const fmm_memory *m, uint64_t va, fsd_entry *out, unsigned *count, bool data) noexcept {
    return syle::irq_detail::walk_apic_pt<fsd_entry, true>(m, va, out, count, data);
}

bool capture(const fmm_memory *m, const fat_exit *e, const uint64_t g[15], const fct_state *s, uint32_t ecx,
             uint32_t edx, fsd_plan *out, bool after) noexcept {
    if (!m || !m->memory || !e || !g || !s || !out || !m->advanced_ept_info || e->qualification != 0x582 ||
        e->reason != 48 || e->linear != UINT64_C(0xfee000f0) || e->physical != e->linear || !(edx & (1u << 9)) ||
        (ecx & (1u << 21)) || s->failed || !s->clock.timer.ready || s->clock.timer.terminal || !fag_valid(&s->device) ||
        (s->clock.timer.armed && !(s->device.apic.irq.svr & 0x100u)) || e->ds_base || e->es_base || e->ss_base ||
        e->blocking || e->pending_debug || e->vectoring || e->entry_event || e->dr7 != 0x400 || !(e->rflags & 2u) ||
        (e->rflags & ~UINT64_C(0x250ed7)))
        return false;
    fsd_plan p{};
    p.live_memory = m;
    p.live_exit = e;
    p.live_gpr = g;
    p.live_apic = s;
    p.memory = *m;
    p.exit = *e;
    p.owner = m->memory->owner;
    p.layout = m->memory->layout;
    p.eptp = m->memory->eptp;
    p.ecx = ecx;
    p.edx = edx;
    const auto *raw = reinterpret_cast<const uint8_t *>(&s->device);
    for (unsigned i = 0; i < sizeof(s->device); ++i)
        p.device_bytes[i] = raw[i];
    uint64_t regs[16]{};
    for (unsigned i = 0; i < 15; ++i)
        p.gpr[i] = g[i];
    for (unsigned i = 0; i < 16; ++i)
        regs[i] = i == 4 ? e->rsp : g[kRegsMap[i]];
    uint8_t bytes[15]{};
    const size_t n = fmm_fetch(m, e->rip, bytes);
    guest_mmio_mov mov{};
    if (n < 4 || bytes[0] != 0x41 || bytes[1] != 0x89 || bytes[2] != 0x1c || bytes[3] != 0x24 ||
        !guest_mmio_mov_decode(bytes, n, e->rip, regs, &mov) || !mov.write || mov.width != 4 || mov.length != 4 ||
        mov.linear != e->linear || mov.store_value != 0x10f)
        return false;
    fag_state staged = s->device;
    uint32_t value = static_cast<uint32_t>(mov.store_value);
    if ((!(value & 0x100u) && s->clock.timer.armed) || !fag_mmio(&staged, 0xf0, 4, true, &value))
        return false;
    p.staged_device = staged;
    unsigned count = 0;
    fsd_entry data[4]{};
    if (!walk(m, mov.linear, data, &count, true) || count != 3 ||
        data[2].value != (after ? UINT64_C(0xfee000e3) : UINT64_C(0xfee000a3)))
        return false;
    const uint64_t physical = (data[2].value & UINT64_C(0xffe00000)) | (mov.linear & 0x1fffffu);
    if (physical != e->physical || !hole(m->memory))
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
        fsd_entry entries[4]{};
        if (!walk(m, e->rip + i, entries, &count, false))
            return false;
        for (unsigned j = 0; j < count; ++j) {
            if (entries[j].gpa == p.data[2].gpa)
                return false;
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

bool same_device(const fag_state *a, const fag_state *b) noexcept {
#define SAME(field)          \
    if (a->field != b->field) \
        return false
    SAME(ready);
    SAME(lint0_extint_deasserted);
    SAME(lint1_nmi_deasserted);
    SAME(apic.x2apic);
    SAME(apic.ldr);
    SAME(apic.dfr);
    SAME(apic.icr);
    SAME(apic.irq.base);
    SAME(apic.irq.tpr);
    SAME(apic.irq.svr);
    SAME(apic.timer.lvt);
    SAME(apic.timer.divide);
    SAME(apic.timer.initial);
    SAME(apic.timer.deadline);
    SAME(apic.timer.last_now);
    SAME(apic.timer.period);
    SAME(apic.timer.last_expirations);
    SAME(apic.timer.armed);
    SAME(apic.timer.periodic_supported);
    SAME(apic.timer.guest_profile);
    for (unsigned i = 0; i < 6; ++i) {
        SAME(apic.lvt[i]);
    }
    for (unsigned i = 0; i < 8; ++i) {
        SAME(apic.irq.irr[i]);
        SAME(apic.irq.isr[i]);
        SAME(apic.tmr[i]);
        SAME(apic.pending_level[i]);
    }
#undef SAME
    return true;
}

}  // namespace

bool fsd_capture(const fmm_memory *m, const fat_exit *e, const uint64_t g[15], const fct_state *s, uint32_t ecx,
                 uint32_t edx, fsd_plan *out) {
    return capture(m, e, g, s, ecx, edx, out, false);
}

bool fsd_validate(const fsd_plan *p, bool after) {
    if (!p || !p->live_memory || !p->live_exit || !p->live_gpr || !p->live_apic ||
        !same_mode(&p->memory, p->live_memory) || !same_exit(&p->exit, p->live_exit))
        return false;
    if (p->live_apic->failed || p->live_apic->clock.timer.terminal)
        return false;
    const auto *raw = reinterpret_cast<const uint8_t *>(&p->live_apic->device);
    for (unsigned i = 0; i < sizeof(p->device_bytes); ++i)
        if (raw[i] != p->device_bytes[i])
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
    fsd_plan now{};
    if (!capture(p->live_memory, p->live_exit, p->live_gpr, p->live_apic, p->ecx, p->edx, &now, after) ||
        now.leaf_pointer != p->leaf_pointer || now.leaf_token != p->leaf_token || now.length != p->length ||
        now.source_count != p->source_count || !same_device(&now.staged_device, &p->staged_device) ||
        !fag_valid(&p->staged_device))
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
    return !after || fmm_validate(p->live_memory, p->exit.linear, 4, true, 48, 0x582, p->exit.linear, p->exit.physical,
                                  0, UINT64_C(0xfee000f0), 4);
}

fwd_cas_result fsd_compare_set(const fsd_plan *p, void *ctx,
                               fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t)) {
    if (!p || !cas || (p->transaction.leaf_value & 0x40u) || !fsd_validate(p, false))
        return FWD_CAS_CONFLICT;
    return cas(ctx, p->leaf_pointer, p->transaction.leaf_value, p->transaction.leaf_value | 0x40u);
}

// --- Folded from firmware_apic_svr_dirty_transaction.cpp ---
fat_result fsdt_apply(fsdt_state *s, fct_state *a, uint64_t g[15], const fmm_memory *m, const fat_exit *e, uint32_t ecx,
                      uint32_t edx, bool exclusive, bool c2, void *ctx, bool (*sample)(void *),
                      fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t),
                      bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || !a)
        return FAT_REJECTED;
    if (s->failed) {
        a->failed = true;
        a->clock.timer.terminal = true;
        return FAT_FATAL;
    }
    if (s->consumed || a->failed || a->clock.timer.terminal || !c2 || !sample || !cas || !write)
        return FAT_REJECTED;
    if (!fsd_capture(m, e, g, a, ecx, edx, &s->plan))
        return FAT_REJECTED;
    s->consumed = true;
    if (!fsd_validate(&s->plan, false) || !sample(ctx))
        goto fail;
    if (fsd_compare_set(&s->plan, ctx, cas) != FWD_CAS_OK)
        goto fail;
    s->dirty_known = true;
    if (!fsd_validate(&s->plan, true) || !sample(ctx) || !fsd_validate(&s->plan, true) ||
        ((e->rflags & 0x10000u) && !write(ctx, 0x6820, e->rflags & ~UINT64_C(0x10000))) ||
        !write(ctx, 0x681e, s->plan.transaction.next_rip))
        goto fail;
    a->device.apic.irq.svr = s->plan.staged_device.apic.irq.svr;
    s->complete = true;
    return FAT_COMMITTED;
fail:
    s->failed = true;
    a->failed = true;
    a->clock.timer.terminal = true;
    return FAT_FATAL;
}
