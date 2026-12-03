#ifndef SYLE_VM_SCHEDULER_HPP
#define SYLE_VM_SCHEDULER_HPP

#include <cstdint>

#include "../../include/syle/guest_control.h"

namespace syle {

    /* Lightweight cooperative round-robin vCPU selector with PAUSE-exit backoff. */
    class vm_scheduler final {
        public:
            using runnable_fn = bool (*)(void *ctx, uint32_t cpu_id) noexcept;

            static constexpr uint32_t invalid_cpu = UINT32_MAX;

            vm_scheduler() noexcept = default;
            vm_scheduler(const vm_scheduler &) = delete;
            vm_scheduler &operator=(const vm_scheduler &) = delete;

            /* Pick the next runnable vCPU starting from cursor, skipping backed-off CPUs
             * unless no other runnable CPU is available. Advances cursor on selection. */
            [[nodiscard]] uint32_t pick_next(uint32_t cpu_count, runnable_fn is_runnable, void *ctx) noexcept;

            /* Defer cpu_id for rounds scheduling passes after a PAUSE spin-exit. */
            void note_pause_exit(uint32_t cpu_id, uint32_t backoff_rounds = 1) noexcept;
            void clear_backoff(uint32_t cpu_id) noexcept;
            void reset() noexcept;

        private:
            uint32_t _cursor{};
            uint32_t _pause_backoff[SYLE_GUEST_MAX_VCPUS]{};
    };

}  // namespace syle
#endif /* SYLE_VM_SCHEDULER_HPP */
