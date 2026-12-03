#include "scheduler.hpp"

namespace syle {

    void vm_scheduler::reset() noexcept {
        _cursor = 0;
        for (uint32_t i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
            _pause_backoff[i] = 0;
        }
    }

    void vm_scheduler::note_pause_exit(uint32_t cpu_id, uint32_t backoff_rounds) noexcept {
        if (cpu_id < SYLE_GUEST_MAX_VCPUS) {
            _pause_backoff[cpu_id] = backoff_rounds;
        }
    }

    void vm_scheduler::clear_backoff(uint32_t cpu_id) noexcept {
        if (cpu_id < SYLE_GUEST_MAX_VCPUS) {
            _pause_backoff[cpu_id] = 0;
        }
    }

    uint32_t vm_scheduler::pick_next(uint32_t cpu_count, runnable_fn is_runnable, void *ctx) noexcept {
        if (!cpu_count || !is_runnable)
            return invalid_cpu;
        if (cpu_count > SYLE_GUEST_MAX_VCPUS)
            cpu_count = SYLE_GUEST_MAX_VCPUS;

        uint32_t fallback = invalid_cpu;
        for (uint32_t offset = 0; offset < cpu_count; ++offset) {
            const uint32_t id = (_cursor + offset) % cpu_count;
            if (!is_runnable(ctx, id))
                continue;
            if (_pause_backoff[id] > 0) {
                --_pause_backoff[id];
                if (fallback == invalid_cpu)
                    fallback = id;
                continue;
            }
            _cursor = (id + 1u) % cpu_count;
            return id;
        }

        if (fallback != invalid_cpu) {
            _cursor = (fallback + 1u) % cpu_count;
        }
        return fallback;
    }

}  // namespace syle
