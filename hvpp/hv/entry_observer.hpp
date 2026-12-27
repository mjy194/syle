#pragma once
#include <cstdint>

namespace syle {
    enum class entry_phase : uint8_t { before, after, confirmed_exit };
    // Runs synchronously on the entering CPU with guest state staged. No FPU,
    // logging or dispatch. Only confirmed_exit carries an architectural code.
    using entry_observer = void (*)(void *smp_ctx, uint32_t vcpu, entry_phase, uint32_t code) noexcept;
}
