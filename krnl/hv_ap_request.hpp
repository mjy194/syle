#pragma once
#include <cstdint>

namespace syle::mach::detail_rt {
    // One producer at a time, one permanent AP consumer. A timeout transfers release
    // responsibility to the consumer, never the lifetime of the callback's arguments.
    template<unsigned Receipts>
    struct ap_request {
        enum : uint32_t { idle, filling, submitted, completed, detached };
        uint32_t call_state{};
        bool (*call_fn)(void *) noexcept {};
        void *call_ctx{};
        bool result{};
        uint64_t token{};
        unsigned receipt{};
        uint64_t retired[Receipts]{};

        bool reserve(uint64_t external_token = 0) noexcept {
            uint32_t expected = idle;
            if (!__atomic_compare_exchange_n(&call_state, &expected, filling, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return false;
            token = external_token;
            if (!token) return true;
            for (receipt = 0; receipt < Receipts; ++receipt)
                if (!__atomic_load_n(&retired[receipt], __ATOMIC_ACQUIRE)) return true;
            release();
            return false;
        }
        void submit(bool (*fn)(void *) noexcept, void *ctx) noexcept {
            call_fn = fn;
            call_ctx = ctx;
            __atomic_store_n(&call_state, submitted, __ATOMIC_RELEASE);
        }
        void release() noexcept {
            __atomic_store_n(&call_state, idle, __ATOMIC_RELEASE);
        }
        bool execute() noexcept {
            const auto state = __atomic_load_n(&call_state, __ATOMIC_ACQUIRE);
            if (state != submitted && state != detached) return false;
            result = call_fn(call_ctx);
            uint32_t expected = submitted;
            if (!__atomic_compare_exchange_n(&call_state, &expected, completed, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
                if (token) __atomic_store_n(&retired[receipt], token, __ATOMIC_RELEASE);
                release();
            }
            return true;
        }
        // true keeps the slot exclusively owned until the caller copies all outputs.
        bool wait(unsigned spins) noexcept {
            while (spins--) {
                if (__atomic_load_n(&call_state, __ATOMIC_ACQUIRE) == completed) return true;
                __asm__ volatile("pause" ::: "memory");
            }
            uint32_t expected = submitted;
            return !__atomic_compare_exchange_n(&call_state, &expected, detached, false, __ATOMIC_ACQ_REL,
                                                 __ATOMIC_ACQUIRE) && expected == completed;
        }
        bool collect(uint64_t id) noexcept {
            if (!id) return false;
            for (auto &record : retired) {
                auto expected = id;
                if (__atomic_compare_exchange_n(&record, &expected, uint64_t{}, false, __ATOMIC_ACQ_REL,
                                                __ATOMIC_RELAXED)) return true;
            }
            return false;
        }
    };
}
