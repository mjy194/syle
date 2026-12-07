#include "orchestrator.hpp"

namespace {

    bool fwd_vmcs_read(void *raw, uint32_t field, uint64_t *val) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->vmcs_read && cfg->vmcs_read(cfg->insn_ctx, field, val);
    }

    bool fwd_vmcs_write(void *raw, uint32_t field, uint64_t val) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->vmcs_write && cfg->vmcs_write(cfg->insn_ctx, field, val);
    }

    bool fwd_gpr_read(void *raw, unsigned reg, uint64_t *val) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->gpr_read && cfg->gpr_read(cfg->insn_ctx, reg, val);
    }

    bool fwd_gpr_write(void *raw, unsigned reg, uint64_t val) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->gpr_write && cfg->gpr_write(cfg->insn_ctx, reg, val);
    }

    bool fwd_cs_identity(void *raw, uint64_t cs, uint64_t ar) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->cs_identity && cfg->cs_identity(cfg->insn_ctx, cs, ar);
    }

    size_t fwd_fetch_insn(void *raw, uint64_t rip, uint8_t out[15]) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return (cfg && cfg->fetch_insn) ? cfg->fetch_insn(cfg->insn_ctx, rip, out) : 0u;
    }

    bool fwd_translate_gva(void *raw, uint64_t ea, bool write, uint64_t *gpa) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->translate_gva && cfg->translate_gva(cfg->insn_ctx, ea, write, gpa);
    }

    bool fwd_ram_range(void *raw, uint64_t gpa, size_t len) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->ram_range && cfg->ram_range(cfg->insn_ctx, gpa, len);
    }

    bool fwd_read_ram(void *raw, uint64_t gpa, void *out, size_t len) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->read_ram && cfg->read_ram(cfg->insn_ctx, gpa, out, len);
    }

    bool fwd_write_ram(void *raw, uint64_t gpa, const void *src, size_t len) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        return cfg && cfg->write_ram && cfg->write_ram(cfg->insn_ctx, gpa, src, len);
    }

    bool check_other_cpu_owns(void *raw, uint64_t page) noexcept {
        const auto *cfg = static_cast<const syle_vm_nested_config *>(raw);
        if (!cfg || !cfg->cpus || !cfg->current || !*cfg->current)
            return false;
        return syle_vm_nested_other_cpu_owns_region(cfg->cpus, cfg->cpu_count, *cfg->current, page);
    }

    syle_nested_status bound_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip, uint32_t insn_len,
                                         uint64_t qualification, uint64_t rflags) noexcept {
        (void)cpu_id;
        const auto *b = static_cast<const syle_vm_nested_binding *>(raw);
        if (!b || !b->snapshot)
            return SYLE_NESTED_FAULT;
        const syle_vm_nested_config cfg = b->snapshot(b->cb_ctx);
        return syle_vm_nested_handle_insn(&cfg, reason, rip, insn_len, qualification, rflags);
    }

    syle_nested_status bound_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write,
                                        uint64_t *value) noexcept {
        (void)cpu_id;
        const auto *b = static_cast<const syle_vm_nested_binding *>(raw);
        if (!b || !b->snapshot)
            return SYLE_NESTED_FAULT;
        const syle_vm_nested_config cfg = b->snapshot(b->cb_ctx);
        return syle_vm_nested_handle_msr(&cfg, msr, write, value);
    }

    syle_nested_status bound_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) noexcept {
        (void)cpu_id;
        (void)budget;
        const auto *b = static_cast<const syle_vm_nested_binding *>(raw);
        if (!b || !b->snapshot)
            return SYLE_NESTED_FAULT;
        const syle_vm_nested_config cfg = b->snapshot(b->cb_ctx);
        return syle_vm_nested_enter_l2_slice(&cfg, consumed);
    }

    bool bound_quiesce(void *raw) noexcept {
        const auto *b = static_cast<const syle_vm_nested_binding *>(raw);
        if (!b || !b->snapshot)
            return false;
        const syle_vm_nested_config cfg = b->snapshot(b->cb_ctx);
        syle_vm_nested_drop_all(&cfg, true);
        return true;
    }

    bool bound_release(void *raw) noexcept {
        const auto *b = static_cast<const syle_vm_nested_binding *>(raw);
        if (!b || !b->snapshot)
            return false;
        const syle_vm_nested_config cfg = b->snapshot(b->cb_ctx);
        syle_vm_nested_drop_all(&cfg, false);
        return true;
    }

}  // namespace

extern "C" {

struct vmx_nested_caps_config syle_vm_nested_build_caps(const struct syle_vm_nested_config *cfg) {
    if (!cfg)
        return vmx_nested_caps_config{};
    return vmx_nested_glue_caps(cfg->extended_caps, cfg->pmu_available, cfg->extra_cr4, cfg->smp, cfg->secondary_caps,
                                cfg->virtual_timer, cfg->cap_timer_shift);
}

struct vmx_nested_glue syle_vm_nested_build_glue(const struct syle_vm_nested_config *cfg) {
    vmx_nested_glue g{};
    if (!cfg)
        return g;
    g.io = cfg->glue_io;
    g.cpus = cfg->cpus;
    g.current = cfg->current;
    g.plan = cfg->plan;
    g.reference = cfg->reference;
    g.tsc_origin = cfg->tsc_origin;
    g.vmxon_page = cfg->vmxon_page;
    g.host_vmcs = cfg->host_vmcs;
    g.vmx_basic = cfg->vmx_basic;
    g.primary_caps = cfg->primary_caps;
    g.secondary_caps = cfg->secondary_caps;
    g.extra_cr4_mask = cfg->extra_cr4_mask;
    g.cpu_count = cfg->cpu_count;
    g.physical_bits = cfg->physical_bits;
    g.timer_shift = cfg->timer_shift;
    g.enabled = cfg->enabled;
    g.smp = cfg->smp;
    g.shadow_large = cfg->shadow_large;
    g.virtual_vpid = cfg->virtual_vpid;
    g.switched_pmu = cfg->switched_pmu;
    g.ordering_cache = cfg->ordering_cache;
    g.virtual_timer = cfg->virtual_timer;
    g.yield_on_pause = cfg->yield_on_pause;
    return g;
}

bool syle_vm_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                          const struct nested_l1_context *current, uint64_t page) {
    if (!cpus || !current)
        return false;
    const nvmx *cur = &current->vmcs;
    for (unsigned i = 0; i < cpu_count; ++i) {
        const nvmx *o = &cpus[i].vmcs;
        if (o != cur && o->root &&
            (page == o->on_region || (o->active && page == o->current) ||
             vmx_nested_find_parked(const_cast<nvmx *>(cpus[i].parked_vmcs), NESTED_PARKED_VMCS, page) != nullptr)) {
            return true;
        }
    }
    return false;
}

struct vmx_nested_insn_io syle_vm_nested_build_insn_io(const struct syle_vm_nested_config *cfg) {
    vmx_nested_insn_io io{};
    if (!cfg || !cfg->current || !*cfg->current)
        return io;
    nested_l1_context *ctx = *cfg->current;
    io.ctx = const_cast<syle_vm_nested_config *>(cfg);
    io.vmcs = &ctx->vmcs;
    io.parked_vmcs = ctx->parked_vmcs;
    io.parked_count = NESTED_PARKED_VMCS;
    io.last_field = &ctx->last_field;
    io.vmx_ops_counter = &ctx->irq0_cost.vmx_ops;
    io.caps = syle_vm_nested_build_caps(cfg);
    io.l1_vmxe_active = ctx->l1_mode && ((ctx->l1_mode->cr4 & 0x2000u) != 0u);
    io.l1_ia32e = ctx->l1_mode && ctx->l1_mode->ia32e;
    io.l1_pic_active = cfg->l1_pic_active;
    io.vmcs_read = cfg->vmcs_read ? fwd_vmcs_read : nullptr;
    io.vmcs_write = cfg->vmcs_write ? fwd_vmcs_write : nullptr;
    io.gpr_read = cfg->gpr_read ? fwd_gpr_read : nullptr;
    io.gpr_write = cfg->gpr_write ? fwd_gpr_write : nullptr;
    io.cs_identity = cfg->cs_identity ? fwd_cs_identity : nullptr;
    io.fetch_insn = cfg->fetch_insn ? fwd_fetch_insn : nullptr;
    io.translate_gva = cfg->translate_gva ? fwd_translate_gva : nullptr;
    io.ram_range = cfg->ram_range ? fwd_ram_range : nullptr;
    io.read_ram = cfg->read_ram ? fwd_read_ram : nullptr;
    io.write_ram = cfg->write_ram ? fwd_write_ram : nullptr;
    io.other_cpu_owns_region = check_other_cpu_owns;
    return io;
}

bool syle_vm_nested_reset_shadow_all(const struct syle_vm_nested_config *cfg) {
    if (!cfg || !cfg->cpus)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    for (unsigned id = 0; id < cfg->cpu_count; ++id) {
        if (!vmx_nested_glue_reset_shadow(&g, &cfg->cpus[id]))
            return false;
    }
    return true;
}

void syle_vm_nested_drop_all(const struct syle_vm_nested_config *cfg, bool keep_suspended) {
    if (!cfg || !cfg->enabled)
        return;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    vmx_nested_glue_drop_all(&g, keep_suspended);
}

bool syle_vm_nested_reentry_event(const struct syle_vm_nested_config *cfg, struct nested_l1_context *ctx) {
    if (!cfg || !ctx)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_reentry_event(&g, ctx);
}

bool syle_vm_nested_read_msr(const struct syle_nested_ops *ops, uint64_t g[15], uint64_t rip, unsigned len,
                             bool (*wr_fn)(uint32_t, uint64_t)) {
    if (!ops || !ops->handle_msr || !g || !wr_fn || len != 2u)
        return false;
    const uint32_t id = static_cast<uint32_t>(g[2]);
    uint64_t value = 0;
    if (ops->handle_msr(ops->ctx, 0u, id, false, &value) != SYLE_NESTED_CONTINUE)
        return false;
    g[0] = static_cast<uint32_t>(value);
    g[3] = value >> 32;
    return wr_fn(0x681eu, rip + len);
}

enum syle_nested_status syle_vm_nested_handle_insn(const struct syle_vm_nested_config *cfg, uint32_t reason,
                                                   uint64_t rip, uint32_t insn_len, uint64_t qualification,
                                                   uint64_t rflags) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue glue = syle_vm_nested_build_glue(cfg);
    vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    io.execution = &glue;
    return vmx_nested_glue_handle_insn(&io, reason, rip, insn_len, qualification, rflags);
}

enum syle_nested_status syle_vm_nested_handle_msr(const struct syle_vm_nested_config *cfg, uint32_t msr, bool write,
                                                  uint64_t *value) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    return vmx_nested_glue_handle_msr(&io, msr, write, value);
}

enum syle_nested_status syle_vm_nested_enter_l2_slice(const struct syle_vm_nested_config *cfg, uint64_t *consumed) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_enter_l2_slice(&g, consumed);
}

bool syle_vm_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_vm_nested_binding *binding, bool smp,
                             struct syle_nested_ops *ops) {
    if (!engine || !binding || !binding->snapshot || !ops)
        return false;
    vmx_nested_host_hooks hooks{};
    hooks.ctx = binding;
    hooks.handle_insn = bound_handle_insn;
    hooks.handle_msr = bound_handle_msr;
    hooks.enter_l2_slice = smp ? bound_enter_l2_slice : nullptr;
    hooks.quiesce = bound_quiesce;
    hooks.release = bound_release;
    return vmx_nested_glue_bind(engine, &hooks, smp, ops);
}

void syle_vm_nested_trace_rdtsc(struct syle_vm_nested_clock_trace_log *log, uint64_t owner, uint64_t *gpr,
                                uint64_t exit_tsc, const struct vmx_nested_rdtsc_result *res,
                                const struct syle_vm_nested_timer_counters *timers,
                                bool (*read_reg)(uint64_t *, unsigned, uint64_t *)) {
    if (!log || !gpr || !res || !timers || !read_reg)
        return;
    uint64_t tag = 0, index = 0;
    if ((res->cs & 3u) == 3u && read_reg(gpr, 10u, &tag) &&
        tag == UINT64_C(0x53594c45434c4b31) && read_reg(gpr, 11u, &index) &&
        log->count < SYLE_VM_NESTED_CLOCK_TRACE_CAP) {
        log->entries[log->count++] = {index, owner, res->sample_tsc, exit_tsc, res->offset, res->value,
                                      timers[owner]};
    }
}

void syle_vm_nested_trace_timer(struct syle_vm_nested_timer_counters *counters, unsigned event) {
    if (!counters)
        return;
    if (event == VMX_GLUE_TIMER_SUBMIT)
        ++counters->l2_submit;
    else if (event == VMX_GLUE_TIMER_DELIVER)
        ++counters->l2_deliver;
    else if (event == VMX_GLUE_TIMER_EXPIRED)
        ++counters->l1_vmx_expired;
}

}  // extern "C"
