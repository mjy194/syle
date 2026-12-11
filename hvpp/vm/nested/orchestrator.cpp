#include "orchestrator.h"

extern "C" {

bool syle_vm_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                          const struct nested_l1_context *current, uint64_t page) {
    return syle_nested_other_cpu_owns_region(cpus, cpu_count, current, page);
}

bool syle_vm_nested_reset_shadow_all(const struct syle_vm_nested_config *cfg) {
    return syle_nested_reset_shadow_all(cfg);
}

void syle_vm_nested_drop_all(const struct syle_vm_nested_config *cfg, bool keep_suspended) {
    syle_nested_drop_all(cfg, keep_suspended);
}

bool syle_vm_nested_reentry_event(const struct syle_vm_nested_config *cfg, struct nested_l1_context *ctx) {
    return syle_nested_reentry_event(cfg, ctx);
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
    return syle_nested_handle_insn(cfg, reason, rip, insn_len, qualification, rflags);
}

enum syle_nested_status syle_vm_nested_handle_msr(const struct syle_vm_nested_config *cfg, uint32_t msr, bool write,
                                                  uint64_t *value) {
    return syle_nested_handle_msr(cfg, msr, write, value);
}

enum syle_nested_status syle_vm_nested_enter_l2_slice(const struct syle_vm_nested_config *cfg, uint64_t *consumed) {
    return syle_nested_enter_l2_slice(cfg, consumed);
}

bool syle_vm_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_vm_nested_binding *binding, bool smp,
                             struct syle_nested_ops *ops) {
    return syle_nested_bind_ops(engine, binding, smp, ops);
}

void syle_vm_nested_trace_rdtsc(struct syle_vm_nested_clock_trace_log *log, uint64_t owner, uint64_t *gpr,
                                uint64_t exit_tsc, const struct vmx_nested_rdtsc_result *res,
                                const struct syle_vm_nested_timer_counters *timers,
                                bool (*read_reg)(uint64_t *, unsigned, uint64_t *)) {
    if (!log || !gpr || !res || !timers || !read_reg)
        return;
    uint64_t cs = 0, sample_tsc = 0, offset = 0, value = 0;
    if (!syle_nested_rdtsc_fields(res, &cs, &sample_tsc, &offset, &value))
        return;
    uint64_t tag = 0, index = 0;
    if ((cs & 3u) == 3u && read_reg(gpr, 10u, &tag) &&
        tag == UINT64_C(0x53594c45434c4b31) && read_reg(gpr, 11u, &index) &&
        log->count < SYLE_VM_NESTED_CLOCK_TRACE_CAP) {
        log->entries[log->count++] = {index, owner, sample_tsc, exit_tsc, offset, value,
                                      timers[owner]};
    }
}

void syle_vm_nested_trace_timer(struct syle_vm_nested_timer_counters *counters, unsigned event) {
    if (!counters)
        return;
    if (event == SYLE_NESTED_TIMER_SUBMIT)
        ++counters->l2_submit;
    else if (event == SYLE_NESTED_TIMER_DELIVER)
        ++counters->l2_deliver;
    else if (event == SYLE_NESTED_TIMER_EXPIRED)
        ++counters->l1_vmx_expired;
}

}  // extern "C"
