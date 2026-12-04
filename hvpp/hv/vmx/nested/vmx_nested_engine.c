#include "vmx_nested_engine.h"

#include <stddef.h>

#define VMX_CR4_PCE_BIT (UINT64_C(1) << 8)

bool vmx_nested_msr_supported(uint32_t msr) {
    return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
}

bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value) {
    if (!cfg || !value)
        return false;

    const uint32_t primary = (1u << 2) | (1u << 3) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 11) |
                             (1u << 15) | (1u << 16) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 24) |
                             (1u << 29) | (1u << 31);
    uint32_t effective_msr = msr;
    if (cfg->windows_profile && effective_msr >= 0x48du && effective_msr <= 0x490u)
        effective_msr = 0x481u + (effective_msr - 0x48du);

    switch (effective_msr) {
        case 0x480u:
            *value = NVMX_REVISION | (UINT64_C(4096) << 32) | (UINT64_C(6) << 50);
            if (cfg->windows_profile)
                *value |= UINT64_C(1) << 55;
            return true;
        case 0x481u:
            *value = UINT64_C(9) << 32;
            if (cfg->vmx_timer_enabled)
                *value |= UINT64_C(1) << 38;
            return true;
        case 0x482u:
            *value = (uint64_t)primary << 32;
            return true;
        case 0x483u:
            *value = UINT64_C(0x8204) << 32;
            if (cfg->windows_profile && cfg->pmu_available)
                *value |= UINT64_C(1) << 44;
            return true;
        case 0x484u:
            *value = UINT64_C(0x204) << 32;
            if (cfg->windows_profile && cfg->pmu_available)
                *value |= UINT64_C(1) << 45;
            return true;
        case 0x491u: /* VM functions */
        case 0x492u: /* tertiary controls */
            *value = 0;
            return true;
        case 0x485u:
            *value = cfg->vmx_timer_enabled ? (uint64_t)cfg->timer_shift : 0u;
            return true;
        case 0x486u:
            *value = 0x80000021u;
            return true;
        case 0x487u:
            *value = 0xe005003fu;
            return true;
        case 0x488u:
            *value = 0x2000u;
            return true;
        case 0x489u:
            *value = 0x26f8u | VMX_CR4_PCE_BIT;
            if (cfg->windows_profile)
                *value |= cfg->extra_cr4;
            return true;
        case 0x48au:
            *value = 0x2eu;
            return true;
        case 0x48bu:
            *value = UINT64_C(2) << 32;
            if (cfg->windows_profile)
                *value |= UINT64_C(1) << 37; /* Virtual VPID; VMCS02 runs untagged. */
            if (cfg->secondary_tsc_scaling)
                *value |= UINT64_C(1) << 39;
            return true;
        case 0x48cu:
            *value = (1u << 6) | (1u << 14) | (1u << 20) | (1u << 25) | (1u << 26);
            if (cfg->windows_profile)
                *value |= (1u << 16) | (1u << 17) | (UINT64_C(0xf01) << 32);
            return true;
        default:
            return false;
    }
}

struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page) {
    if (!parked)
        return NULL;
    for (unsigned i = 0; i < count; i++) {
        if (parked[i].active && parked[i].current == page)
            return &parked[i];
    }
    return NULL;
}

bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                    bool (*read_ram)(void *, uint64_t, void *, size_t)) {
    if (!vmcs || !read_ram)
        return false;
    uint64_t tag = 0;
    uint64_t fields[NVMX_FIELDS];
    if (!read_ram(ram_ctx, page + 8u, &tag, sizeof tag))
        return false;
    if (tag != SYLE_VMX_CLEARED_VMCS12_TAG)
        return clear && nvmx_bind_cleared(vmcs, page, NULL);
    return read_ram(ram_ctx, page + 16u, fields, sizeof fields) && nvmx_bind_cleared(vmcs, page, fields);
}

bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                    bool (*write_ram)(void *, uint64_t, const void *, size_t)) {
    if (!fields || !write_ram)
        return false;
    const uint64_t tag = SYLE_VMX_CLEARED_VMCS12_TAG;
    return write_ram(ram_ctx, page + 16u, fields, sizeof(uint64_t) * NVMX_FIELDS) &&
           write_ram(ram_ctx, page + 8u, &tag, sizeof tag);
}

static bool vmx_ops_is_msr_supported(void *raw, uint32_t msr) {
    const struct vmx_nested_engine *e = (const struct vmx_nested_engine *)raw;
    if (!e || !e->bound || e->released || e->failed)
        return false;
    return vmx_nested_msr_supported(msr);
}

static enum syle_nested_status vmx_ops_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                   uint32_t insn_len, uint64_t qualification, uint64_t rflags) {
    struct vmx_nested_engine *e = (struct vmx_nested_engine *)raw;
    if (!e || !e->bound || e->quiesced || e->released || e->failed)
        return SYLE_NESTED_FAULT;
    if (!e->hooks.handle_insn)
        return SYLE_NESTED_NOT_HANDLED;
    enum syle_nested_status st =
        e->hooks.handle_insn(e->hooks.ctx, cpu_id, reason, rip, insn_len, qualification, rflags);
    if (st == SYLE_NESTED_FAULT)
        e->failed = true;
    return st;
}

static enum syle_nested_status vmx_ops_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write,
                                                  uint64_t *value) {
    struct vmx_nested_engine *e = (struct vmx_nested_engine *)raw;
    if (!e || !e->bound || e->quiesced || e->released || e->failed || !value)
        return SYLE_NESTED_FAULT;
    if (!e->hooks.handle_msr)
        return SYLE_NESTED_NOT_HANDLED;
    enum syle_nested_status st = e->hooks.handle_msr(e->hooks.ctx, cpu_id, msr, write, value);
    if (st == SYLE_NESTED_FAULT)
        e->failed = true;
    return st;
}

static enum syle_nested_status vmx_ops_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) {
    struct vmx_nested_engine *e = (struct vmx_nested_engine *)raw;
    if (!e || !e->bound || e->quiesced || e->released || e->failed)
        return SYLE_NESTED_FAULT;
    if (!e->hooks.enter_l2_slice)
        return SYLE_NESTED_NOT_HANDLED;
    enum syle_nested_status st = e->hooks.enter_l2_slice(e->hooks.ctx, cpu_id, budget, consumed);
    if (st == SYLE_NESTED_FAULT)
        e->failed = true;
    return st;
}

static bool vmx_ops_quiesce(void *raw) {
    struct vmx_nested_engine *e = (struct vmx_nested_engine *)raw;
    if (!e || !e->bound || e->released)
        return false;
    if (e->hooks.quiesce && !e->hooks.quiesce(e->hooks.ctx)) {
        e->failed = true;
        return false;
    }
    e->quiesced = true;
    return true;
}

static bool vmx_ops_release(void *raw) {
    struct vmx_nested_engine *e = (struct vmx_nested_engine *)raw;
    if (!e || !e->bound)
        return false;
    if (e->released)
        return true;
    if (e->hooks.release && !e->hooks.release(e->hooks.ctx)) {
        e->failed = true;
        return false;
    }
    e->quiesced = true;
    e->released = true;
    return true;
}

bool vmx_nested_engine_bind(struct vmx_nested_engine *engine, const struct vmx_nested_host_hooks *hooks,
                            struct syle_nested_ops *out_ops) {
    if (!engine || !hooks || !out_ops)
        return false;
    *engine = (struct vmx_nested_engine){
        .hooks = *hooks,
        .bound = true,
        .quiesced = false,
        .released = false,
        .failed = false,
    };
    *out_ops = (struct syle_nested_ops){
        .ctx = engine,
        .is_msr_supported = vmx_ops_is_msr_supported,
        .handle_insn = vmx_ops_handle_insn,
        .handle_msr = vmx_ops_handle_msr,
        .enter_l2_slice = vmx_ops_enter_l2_slice,
        .quiesce = vmx_ops_quiesce,
        .release = vmx_ops_release,
    };
    return true;
}
