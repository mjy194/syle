#ifndef SYLE_HV_VMX_NESTED_VMCS_STATE_H
#define SYLE_HV_VMX_NESTED_VMCS_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "vmx_nested_context.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* Narrow callback table for VMCS02<->VMCS12 reflection, exit save, and event reentry. */
    struct vmx_nested_vmcs_io {
            void *ctx;
            bool windows_profile;
            uint64_t switchable_cr4;
            uint32_t *pmu_global_out; /* Optional (Windows profile); receives host IA32_PERF_GLOBAL_CTRL. */

            bool (*vmcs_read)(void *ctx, uint32_t field, uint64_t *out);
            bool (*vmcs_write)(void *ctx, uint32_t field, uint64_t value);
            bool (*batch_exec)(void *ctx, struct nested_vmcs_batch *batch, bool write);
            void (*on_cr_mismatch)(void *ctx, uint64_t cr0, uint64_t cr3, uint64_t cr4,
                                   uint64_t cur_cr0, uint64_t cur_cr3, uint64_t cur_cr4);
    };

    bool vmx_nested_batch_add(struct nested_vmcs_batch *b, uint32_t field, uint64_t value);
    bool vmx_nested_event_has_len(uint64_t info);
    bool vmx_nested_event_valid(uint64_t info);
    bool vmx_nested_reentry_event(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io);
    bool vmx_nested_reflect_host(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io);
    bool vmx_nested_save_exit(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                              const uint32_t *plan_encodings, unsigned plan_count);
    bool vmx_nested_sync_irq_window(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                                    uint64_t vmcs12_primary, bool want);
    bool vmx_nested_preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                                  uint32_t timer_shift, void *clock_ctx,
                                  bool (*sample_tsc)(void *ctx, uint64_t *tsc_out), uint64_t *ticks_out);
    bool vmx_nested_debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr);
    int vmx_nested_cache_intercept_policy(const struct nvmx *vmcs, uint64_t reason, uint64_t sec);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    [[nodiscard]] bool batch_add(nested_vmcs_batch &batch, uint32_t field, uint64_t value) noexcept;
    [[nodiscard]] bool event_has_len(uint64_t info) noexcept;
    [[nodiscard]] bool event_valid(uint64_t info) noexcept;
    [[nodiscard]] bool reentry_event(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool reflect_host(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool save_exit(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                 const uint32_t *plan_encodings, unsigned plan_count) noexcept;
    [[nodiscard]] bool sync_irq_window(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                       uint64_t vmcs12_primary, bool want) noexcept;
    [[nodiscard]] bool preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                                     uint32_t timer_shift, void *clock_ctx,
                                     bool (*sample_tsc)(void *ctx, uint64_t *tsc_out),
                                     uint64_t &ticks_out) noexcept;
    [[nodiscard]] bool debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) noexcept;
    [[nodiscard]] int cache_intercept_policy(const nvmx &vmcs, uint64_t reason, uint64_t sec) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_VMCS_STATE_H */
