#ifndef SYLE_CORE_BUSY_SCOPE_HPP
#define SYLE_CORE_BUSY_SCOPE_HPP

namespace syle::detail {

    /* The caller has already rejected reentry. This owns only a software busy
     * flag: no fallible resource cleanup or host restoration is deferred here. */
    class busy_scope final {
        public:
            explicit busy_scope(bool &busy) noexcept : _busy(busy), _previous(busy) {
                _busy = true;
            }

            ~busy_scope() noexcept {
                _busy = _previous;
            }

            busy_scope(const busy_scope &) = delete;
            busy_scope &operator=(const busy_scope &) = delete;
            busy_scope(busy_scope &&) = delete;
            busy_scope &operator=(busy_scope &&) = delete;

        private:
            bool &_busy;
            bool _previous;
    };

}  // namespace syle::detail
#endif
