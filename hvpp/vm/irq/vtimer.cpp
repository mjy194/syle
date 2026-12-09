#include "vtimer.hpp"

namespace syle {

    void vtimer::set_now(uint64_t now_ns) noexcept {
        if (_failed)
            return;
        if (now_ns < _last_now_ns) {
            _failed = true;
            _armed = false;
            return;
        }
        _last_now_ns = now_ns;
    }

    void vtimer::arm_once(uint64_t dl_ns) noexcept {
        if (_failed)
            return;
        _periodic = false;
        _period_ns = 0;
        _deadline_ns = dl_ns;
        _armed = true;
    }

    void vtimer::arm_period(uint64_t per_ns) noexcept {
        if (_failed)
            return;
        if (!per_ns) {
            disarm();
            return;
        }
        if (per_ns > UINT64_MAX - _last_now_ns) {
            _failed = true;
            _armed = false;
            return;
        }
        _periodic = true;
        _period_ns = per_ns;
        _deadline_ns = _last_now_ns + per_ns;
        _armed = true;
    }

    void vtimer::disarm() noexcept {
        _armed = false;
        _periodic = false;
        _deadline_ns = 0;
        _period_ns = 0;
    }

    bool vtimer::poll(uint64_t now_ns, uint8_t &vec) noexcept {
        if (_failed || now_ns < _last_now_ns)
            return false;
        _last_now_ns = now_ns;
        if (!_armed || now_ns < _deadline_ns)
            return false;
        if (_periodic) {
            if (!advance_periodic(now_ns, _deadline_ns, _period_ns, _expirations)) {
                _failed = true;
                _armed = false;
                return false;
            }
        } else {
            _armed = false;
            _deadline_ns = 0;
            if (_expirations < UINT64_MAX)
                ++_expirations;
        }
        if (_masked || _vector < 16u)
            return false;
        vec = _vector;
        return true;
    }

    uint64_t vtimer::remaining_ns(uint64_t now_ns) const noexcept {
        if (_failed || !_armed || now_ns >= _deadline_ns)
            return 0;
        return _deadline_ns - now_ns;
    }

}  // namespace syle
