#ifndef SYLE_VM_VCLOCK_HPP
#define SYLE_VM_VCLOCK_HPP

#include <cstdint>

namespace syle {

    /* VM-scoped monotonic virtual clock over an injected host reference sampler.
     * Tracks pause-frozen offsets independently of individual timer devices. */
    class vclock final {
        public:
            using sample_fn = bool (*)(void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept;

            vclock() noexcept = default;

            explicit vclock(sample_fn sampler, void *ctx, bool freeze_on_pause = true) noexcept
                : _sampler(sampler), _ctx(ctx), _freeze_on_pause(freeze_on_pause) {}

            vclock(const vclock &) = delete;
            vclock &operator=(const vclock &) = delete;
            vclock(vclock &&) = delete;
            vclock &operator=(vclock &&) = delete;

            /* Bind sampler before start; fails if already started. */
            [[nodiscard]] bool bind(sample_fn sampler, void *ctx, bool freeze_on_pause = true) noexcept;
            /* Capture initial reference origin and epoch; failure leaves clock stopped. */
            [[nodiscard]] bool start() noexcept;
            /* Freeze virtual time (if freeze_on_pause) at the current monotonic sample. */
            [[nodiscard]] bool pause() noexcept;
            /* Resume virtual time, accumulating paused interval; rejects epoch drift. */
            [[nodiscard]] bool resume() noexcept;
            /* Compute monotonic guest virtual nanoseconds; leaves out_ns untouched on failure. */
            [[nodiscard]] bool now_ns(uint64_t &out_ns) const noexcept;

            bool started() const noexcept {
                return _started;
            }

            bool paused() const noexcept {
                return _paused;
            }

            bool failed() const noexcept {
                return _failed;
            }

            uint64_t epoch() const noexcept {
                return _epoch;
            }

            [[nodiscard]] uint64_t offset_ns() const noexcept {
                return _origin_ns + _accumulated_pause_ns;
            }

        private:
            friend class vm;

            // Only after the owning VM has drained and released its backend.
            void reset() noexcept {
                _sampler = nullptr;
                _ctx = nullptr;
                _origin_ns = _last_ref_ns = _paused_at_ns = _accumulated_pause_ns = _epoch = 0;
                _freeze_on_pause = true;
                _started = _paused = _failed = _starting = false;
            }

            [[nodiscard]] bool sample_checked(uint64_t &out_ns) const noexcept;

            sample_fn _sampler{};
            void *_ctx{};
            uint64_t _origin_ns{};
            mutable uint64_t _last_ref_ns{};
            uint64_t _paused_at_ns{};
            uint64_t _accumulated_pause_ns{};
            uint64_t _epoch{};
            bool _freeze_on_pause{true};
            bool _started{};
            bool _paused{};
            mutable bool _failed{};
            bool _starting{};
    };

}  // namespace syle
#endif /* SYLE_VM_VCLOCK_HPP */
