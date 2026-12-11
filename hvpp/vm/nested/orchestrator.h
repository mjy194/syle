#ifndef SYLE_VM_NESTED_ORCHESTRATOR_H
#define SYLE_VM_NESTED_ORCHESTRATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../hv/abi/nested_ops.h"

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

struct syle_vm_nested_timer_counters {
    uint64_t l1_expired, l1_late_ticks, l1_max_late, l1_batched, l1_accept, l1_reflect;
    uint64_t l2_submit, l2_deliver, l1_vmx_expired;
};

struct syle_vm_nested_clock_trace_entry {
    uint64_t index, owner, host_ref, host_exit_tsc, offset, guest_tsc;
    struct syle_vm_nested_timer_counters timer;
};

enum { SYLE_VM_NESTED_CLOCK_TRACE_CAP = 64 };

struct syle_vm_nested_clock_trace_log {
    struct syle_vm_nested_clock_trace_entry entries[SYLE_VM_NESTED_CLOCK_TRACE_CAP];
    unsigned count;
};

/* Explicit per-VM nested orchestration configuration & binding types live in hv/abi/nested_ops.h. */
#define syle_vm_nested_config syle_nested_config
#define syle_vm_nested_binding syle_nested_binding

/* Returns true if any other L1 CPU owns the given physical page as VMXON, current VMCS, or parked VMCS. */
bool syle_vm_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                          const struct nested_l1_context *current, uint64_t page);

bool syle_vm_nested_reset_shadow_all(const struct syle_vm_nested_config *cfg);
void syle_vm_nested_drop_all(const struct syle_vm_nested_config *cfg, bool keep_suspended);
bool syle_vm_nested_reentry_event(const struct syle_vm_nested_config *cfg, struct nested_l1_context *ctx);
bool syle_vm_nested_read_msr(const struct syle_nested_ops *ops, uint64_t g[15], uint64_t rip, unsigned len,
                             bool (*wr_fn)(uint32_t, uint64_t));

enum syle_nested_status syle_vm_nested_handle_insn(const struct syle_vm_nested_config *cfg, uint32_t reason,
                                                   uint64_t rip, uint32_t insn_len, uint64_t qualification,
                                                   uint64_t rflags);
enum syle_nested_status syle_vm_nested_handle_msr(const struct syle_vm_nested_config *cfg, uint32_t msr, bool write,
                                                  uint64_t *value);
enum syle_nested_status syle_vm_nested_enter_l2_slice(const struct syle_vm_nested_config *cfg, uint64_t *consumed);

bool syle_vm_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_vm_nested_binding *binding, bool smp,
                             struct syle_nested_ops *ops);

void syle_vm_nested_trace_rdtsc(struct syle_vm_nested_clock_trace_log *log, uint64_t owner, uint64_t *gpr,
                                uint64_t exit_tsc, const struct vmx_nested_rdtsc_result *res,
                                const struct syle_vm_nested_timer_counters *timers,
                                bool (*read_reg)(uint64_t *, unsigned, uint64_t *));
void syle_vm_nested_trace_timer(struct syle_vm_nested_timer_counters *counters, unsigned event);

#ifdef __cplusplus
}
#endif


#ifdef __cplusplus
#include "../vm_profile.h"

namespace syle::vm_nested {

    /* Apply pure VM profile policies onto a nested configuration without platform macros. */
    inline void apply_profile(syle_vm_nested_config &cfg, const syle::vm_profile &profile) noexcept {
        cfg.smp = profile.smp;
        cfg.extended_caps = profile.native_irq_policy;
        cfg.shadow_large = profile.native_irq_policy;
        cfg.virtual_vpid = profile.native_irq_policy;
        cfg.switched_pmu = profile.native_irq_policy;
        cfg.ordering_cache = profile.native_irq_policy;
    }

    class orchestrator final {
        public:
            constexpr orchestrator() noexcept = default;
            orchestrator(const orchestrator &) = delete;
            orchestrator &operator=(const orchestrator &) = delete;
            orchestrator(orchestrator &&) = delete;
            orchestrator &operator=(orchestrator &&) = delete;

            static bool reset_shadow_all(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_reset_shadow_all(&cfg);
            }

            static void drop_all(const syle_vm_nested_config &cfg, bool keep_suspended) noexcept {
                syle_vm_nested_drop_all(&cfg, keep_suspended);
            }

            static bool reentry_event(const syle_vm_nested_config &cfg, nested_l1_context &ctx) noexcept {
                return syle_vm_nested_reentry_event(&cfg, &ctx);
            }

            /* One orchestrator owns a single live binding slot; duplicate or invalid bind() calls
             * fail cleanly without mutating an already-active binding. */
            [[nodiscard]] bool bind(vmx_nested_engine &engine, void *cb_ctx,
                                    syle_vm_nested_config (*snapshot)(void *), bool smp,
                                    syle_nested_ops &ops) & noexcept {
                if (_bound || !snapshot)
                    return false;
                const syle_vm_nested_binding prev = _binding;
                _binding = {cb_ctx, snapshot};
                if (!syle_vm_nested_bind_ops(&engine, &_binding, smp, &ops)) {
                    _binding = prev;
                    return false;
                }
                _bound = true;
                return true;
            }
            bool bind(vmx_nested_engine &, void *, syle_vm_nested_config (*)(void *), bool,
                      syle_nested_ops &) && = delete;

        private:
            syle_vm_nested_binding _binding{};
            bool _bound{};
    };

}  // namespace syle::vm_nested
}
#endif /* __cplusplus */

#endif /* SYLE_VM_NESTED_ORCHESTRATOR_H */
