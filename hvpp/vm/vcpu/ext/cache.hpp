#pragma once
#include "cache.h"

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
