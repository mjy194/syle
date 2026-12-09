#ifndef SYLE_VM_NESTED_ORCHESTRATOR_H
#define SYLE_VM_NESTED_ORCHESTRATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../hv/abi/nested_ops.h"
#include "../../hv/vmx/nested/vmx_nested_context.h"
#include "../../hv/vmx/nested/vmx_nested_engine.h"
#include "../../hv/vmx/nested/vmx_nested_glue.h"
#include "../../hv/vmx/nested/vmx_nested_insn.h"
#include "../../hv/vmx/nested/vmx_nested_runtime.h"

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

/* Explicit per-VM nested orchestration configuration assembled by the VM/platform layer.
 * Carries zero compile-time guest OS policy macros; all capabilities and flags are data. */
struct syle_vm_nested_config {
    const struct vmx_nested_glue_io *glue_io;
    struct nested_l1_context *cpus;
    struct nested_l1_context **current;
    const struct lvp_plan *plan;
    const uint64_t *reference;
    uint64_t tsc_origin;
    uint64_t vmxon_page;
    uint64_t host_vmcs;
    uint64_t vmx_basic;
    uint64_t primary_caps;
    uint64_t secondary_caps;
    uint64_t extra_cr4_mask;
    uint64_t extra_cr4;
    unsigned cpu_count;
    unsigned physical_bits;
    unsigned timer_shift;
    unsigned cap_timer_shift;
    bool enabled;
    bool smp;
    bool extended_caps;
    bool pmu_available;
    bool shadow_large;
    bool virtual_vpid;
    bool switched_pmu;
    bool ordering_cache;
    bool virtual_timer;
    bool yield_on_pause;
    bool l1_pic_active;

    /* Instruction-level platform callbacks for VMX instruction & MSR exits. */
    void *insn_ctx;
    bool (*vmcs_read)(void *, uint32_t, uint64_t *);
    bool (*vmcs_write)(void *, uint32_t, uint64_t);
    bool (*gpr_read)(void *, unsigned, uint64_t *);
    bool (*gpr_write)(void *, unsigned, uint64_t);
    bool (*cs_identity)(void *, uint64_t, uint64_t);
    size_t (*fetch_insn)(void *, uint64_t, uint8_t[15]);
    bool (*translate_gva)(void *, uint64_t, bool, uint64_t *);
    bool (*ram_range)(void *, uint64_t, size_t);
    bool (*read_ram)(void *, uint64_t, void *, size_t);
    bool (*write_ram)(void *, uint64_t, const void *, size_t);
};

/* Stable binding stored by the caller so vmx_nested_host_hooks can snapshot live VM state. */
struct syle_vm_nested_binding {
    void *cb_ctx;
    struct syle_vm_nested_config (*snapshot)(void *);
};

struct vmx_nested_caps_config syle_vm_nested_build_caps(const struct syle_vm_nested_config *cfg);
struct vmx_nested_glue syle_vm_nested_build_glue(const struct syle_vm_nested_config *cfg);

/* Returns true if any other L1 CPU owns the given physical page as VMXON, current VMCS, or parked VMCS. */
bool syle_vm_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                          const struct nested_l1_context *current, uint64_t page);

struct vmx_nested_insn_io syle_vm_nested_build_insn_io(const struct syle_vm_nested_config *cfg);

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

            static vmx_nested_caps_config build_caps(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_caps(&cfg);
            }

            static vmx_nested_glue build_glue(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_glue(&cfg);
            }

            /* Returned vmx_nested_insn_io borrows &cfg via io.ctx; cfg must outlive all uses. */
            static vmx_nested_insn_io build_insn_io(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_insn_io(&cfg);
            }
            static vmx_nested_insn_io build_insn_io(const syle_vm_nested_config &&) = delete;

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
