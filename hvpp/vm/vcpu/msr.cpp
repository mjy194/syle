#include "../../hv/abi/hw_field.h"
#include "msr.h"
#include "vcpu.hpp"

using syle::msr_instruction;

static constexpr bool canonical(uint64_t x) {
    return msr_instruction::canonical(x);
}

static bool value_ok(uint32_t id, uint64_t x) {
    switch (id) {
        case 0xc0000100u:
        case 0xc0000102u:
        case 0xc0000082u:
        case 0xc0000083u:
            return canonical(x);
        case 0xc0000081u:
            return (uint32_t)x == 0;
        case 0xc0000084u:
            return (x >> 32) == 0;
        default:
            return false;
    }
}

bool lmbr_apply(uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned length, uint32_t basic,
                uint32_t ext, uint64_t fs, struct lvs_state *s, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!gpr || !s || ((uintptr_t)s & 15) || !write || !s->ready || s->host_dirty || !s->guest_valid ||
        !(basic & (1u << 5)) || !(ext & (1u << 29)))
        return false;
    const msr_instruction instruction(gpr[0], gpr[2], gpr[3], rip, cpl, reason, length);
    if (!instruction.valid())
        return false;
    uint32_t id = instruction.index();
    bool is_fs = id == 0xc0000100u;
    unsigned slot = LVS_MSR_COUNT;
    if (!is_fs) {
        if (id != 0xc0000102u && (id < 0xc0000081u || id > 0xc0000084u))
            return false;
        if (id >= 0xc0000081u && id <= 0xc0000084u && !(ext & (1u << 11)))
            return false;
        for (unsigned i = 0; i < LVS_MSR_COUNT; i++)
            if (lvs_msr_ids[i] == id) {
                slot = i;
                break;
            }
        if (slot == LVS_MSR_COUNT)
            return false;
    }
    auto *hc = s->execution ? static_cast<syle::vcpu *>(s->execution)->hv_cpu() : nullptr;
    uint64_t current = fs;
    if (!is_fs) {
        if (hc) {
            if (hc->get_msr(id, current) != syle::hv_status::ok)
                return false;
        } else {
            current = s->guest.msr[slot];
        }
    }
    if (!value_ok(id, current))
        return false;
    uint64_t value = instruction.writes() ? instruction.value() : current;
    if (!value_ok(id, value))
        return false;
    if (instruction.writes() && !is_fs && hc && hc->quarantined())
        return false;
    if (is_fs && instruction.writes() && !write(ctx, 0x680e, value))
        return false;
    if (!write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), instruction.next_rip()))
        return false;
    /* No fallible work remains. Software state changes commit after RIP. */
    if (instruction.writes()) {
        if (!is_fs) {
            if (hc)
                (void)hc->set_msr(id, value);
            s->guest.msr[slot] = value;
        }
    } else {
        gpr[0] = (uint32_t)value;
        gpr[3] = (uint32_t)(value >> 32);
    }
    return true;
}

bool lvm_gs_emulate(const struct lvm_gs_state *s, uint64_t reason, unsigned len, struct lvm_gs_change *out) {
    if (!s || !out)
        return false;
    const msr_instruction instruction(s->rax, s->rcx, s->rdx, s->rip, s->cpl, reason, len);
    if (!instruction.valid() || instruction.index() != UINT32_C(0xc0000101) || !canonical(s->gs_base))
        return false;
    lvm_gs_change c{};
    c.next = *s;
    if (instruction.writes()) {
        uint64_t v = instruction.value();
        if (!canonical(v))
            return false;
        c.next.gs_base = v;
        c.write_vmcs = true;
        c.field = 0x6810;
        c.value = v;
    } else {
        c.next.rax = (uint32_t)s->gs_base;
        c.next.rdx = (uint32_t)(s->gs_base >> 32);
    }
    c.next.rip = instruction.next_rip();
    *out = c;
    return true;
}

bool lgsc_apply(uint64_t gpr[15], uint64_t rip, uint64_t gs, unsigned cpl, uint64_t reason, unsigned length, void *ctx,
                bool (*write)(void *, uint32_t, uint64_t)) {
    if (!gpr || !write)
        return false;
    struct lvm_gs_state s = {gpr[0], gpr[2], gpr[3], rip, gs, cpl};
    struct lvm_gs_change c;
    if (!lvm_gs_emulate(&s, reason, length, &c))
        return false;
    if (c.write_vmcs && !write(ctx, c.field, c.value))
        return false;
    if (!write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), c.next.rip))
        return false;
    gpr[0] = c.next.rax;
    gpr[2] = c.next.rcx;
    gpr[3] = c.next.rdx;
    return true;
}

static bool valid(uint32_t id, uint64_t x) {
    return id == 0x174 ? x <= 65535 : canonical(x);
}

bool lse_apply(uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned length, uint32_t basic,
               uint32_t ext, void *r, bool (*read)(void *, uint32_t, uint64_t *), void *w,
               bool (*write)(void *, uint32_t, uint64_t)) {
    if (!g || !read || !write || !(basic & (1u << 5)) || !(ext & (1u << 29)))
        return false;
    const msr_instruction instruction(g[0], g[2], g[3], rip, cpl, reason, length);
    if (!instruction.valid())
        return false;
    uint32_t id = instruction.index();
    if (id < 0x174 || id > 0x176)
        return false;
    uint32_t field = id == 0x174 ? 0x482a : id == 0x175 ? 0x6824 : 0x6826;
    uint64_t current;
    if (!read(r, field, &current) || !valid(id, current))
        return false;
    uint64_t value = instruction.writes() ? instruction.value() : current;
    if (!valid(id, value))
        return false;
    if (instruction.writes() && !write(w, field, value))
        return false;
    if (!write(w, syle_hw_field_id(SYLE_HW_GUEST_RIP), instruction.next_rip()))
        return false;
    if (reason == 31) {
        g[0] = (uint32_t)value;
        g[3] = (uint32_t)(value >> 32);
    }
    return true;
}
