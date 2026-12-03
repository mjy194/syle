#ifndef SYLE_SUPPORT_TX_GUARD_HPP
#define SYLE_SUPPORT_TX_GUARD_HPP

namespace syle::detail {

    /* Two-phase transaction guard for fail-closed state machines:
     * - Rejects reentry or already-poisoned state on construction (latching failed).
     * - Automatically latches failed=true and clears busy=false on early return
     *   unless commit() is explicitly called. */
    class tx_guard final {
        public:
            [[nodiscard]] explicit tx_guard(bool &busy, bool &failed) noexcept : _busy(busy), _failed(failed) {
                if (_busy || _failed) {
                    _failed = true;
                    _active = false;
                    return;
                }
                _busy = true;
                _active = true;
            }

            ~tx_guard() noexcept {
                if (_active) {
                    _failed = true;
                    _busy = false;
                }
            }

            tx_guard(const tx_guard &) = delete;
            tx_guard &operator=(const tx_guard &) = delete;
            tx_guard(tx_guard &&) = delete;
            tx_guard &operator=(tx_guard &&) = delete;

            [[nodiscard]] bool admitted() const noexcept {
                return _active;
            }

            void commit() noexcept {
                if (_active) {
                    _busy = false;
                    _active = false;
                }
            }

        private:
            bool &_busy;
            bool &_failed;
            bool _active{false};
    };

}  // namespace syle::detail
#endif
