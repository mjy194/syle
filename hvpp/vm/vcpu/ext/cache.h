#ifndef SYLE_VM_CACHE_H
#define SYLE_VM_CACHE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../../hv/abi/arch_state.h"
#include "../../../hv/abi/retire.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* Guard an externally validated cache effect and its instruction retirement.
     * Caller proves exit/mode/next-IP and the scoped cache contract before entry.
     * This adds no cache admission or implicit sampling. The effect callback owns
     * its required sampling/order; retire owns RF/RIP/event completion. Both may
     * have partial effects on failure. Failed/reentrant operations poison state;
     * reset only after the stopped execution domain is destroyed. */
    bool fwb_effect(struct fwb_state *, bool exclusive, void *ctx, bool (*effect)(void *), bool (*retire)(void *));
    /* Strict transaction with captured retirement state. Debug single-step and
     * unsupported interruptibility reject before sampling/maintenance. Caller
     * separately proves pending debug/event state and current VMCS identity. */
    bool fwb_apply_retire(struct fwb_state *, uint32_t reason, uint64_t qualification, uint64_t rip, unsigned length,
                          unsigned cpl, const uint8_t *instruction, size_t available, const struct vmx_retirement *,
                          bool exclusive, bool admitted_cache_contract, void *ctx, bool (*sample)(void *),
                          bool (*maintain)(void *), bool (*write)(void *, uint32_t, uint64_t));
    /* Host-only transaction skeleton. Contains NO native WBINVD or default cache
     * maintenance implementation. CPU support is NOT exclusive cache-domain
     * authority. admitted_cache_contract must come from an external scoped
     * maintenance/ownership contract; it cannot be inferred from CPUID/VMX alone.
     * Caller supplies immutable safely fetched bytes. Exact WBINVD: exit54/q0,
     * len2/0f09/CPL0/canonical RIP+2. GPRs are not accessed.
     * !exclusive leaves all state untouched; otherwise any validation/callback
     * failure permanently latches failed. maintain(false) may have partial effects;
     * RIP write failure after maintenance cannot be rolled back or retried.
     * Legacy fwb_apply requires the caller to prove RF/shadow are absent.
     * Order: validate, pre-sample, maintenance, post-sample, RIP commit.
     * Sample callbacks synchronize the admitted clock/event contract; neither
     * sample callback may be omitted or treated as optional success.
     * Reentry on the same state permanently poisons both calls; callbacks must
     * not reset or replace the state. Every callback is followed by a poison
     * check before the next effect. busy is a reentry guard, not a CPU lock.
     * The caller must not resume on any failure. No current native admission is
     * established by this module or its tests. Fresh zeroed state required. */
    bool fwb_apply(struct fwb_state *, uint32_t reason, uint64_t qualification, uint64_t rip, unsigned length,
                   unsigned cpl, const uint8_t *instruction, size_t available, bool exclusive,
                   bool admitted_cache_contract, void *ctx, bool (*sample)(void *), bool (*maintain)(void *),
                   bool (*write)(void *, uint32_t, uint64_t));
#ifdef __cplusplus
    }
#endif


#ifdef __cplusplus
namespace syle {
    // Per-vCPU irreversible effect/retirement guard. The caller supplies the
    // cache-domain authority; hardware CPUID support alone is insufficient.
    class cache_transaction final {
        public:
            explicit cache_transaction(fwb_state &state) noexcept : _state(state) {}

            bool effect(bool exclusive, void *, bool (*)(void *), bool (*)(void *)) noexcept;
            bool apply(uint32_t reason, uint64_t qualification, uint64_t rip, unsigned length, unsigned cpl,
                       const uint8_t *, size_t, const vmx_retirement *, bool exclusive, bool admitted, void *,
                       bool (*sample)(void *), bool (*maintain)(void *),
                       bool (*write)(void *, uint32_t, uint64_t)) noexcept;

        private:
            fwb_state &_state;
    };
}  // namespace syle
}
#endif /* __cplusplus */

#endif
