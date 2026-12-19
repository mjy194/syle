#include "vclock.hpp"

namespace syle {

    bool vclock::bind(sample_fn sampler, void *ctx, bool freeze_on_pause) noexcept {
        if (_started || _starting || !sampler)
            return false;
        _sampler = sampler;
        _ctx = ctx;
        _freeze_on_pause = freeze_on_pause;
        _failed = false;
        return true;
    }

    bool vclock::sample_checked(uint64_t &out_ns) const noexcept {
        if (!_sampler || _failed)
            return false;
        uint64_t ns = 0, ep = 0;
        if (!_sampler(_ctx, ns, ep) || (_started && (ep != _epoch || ns < _last_ref_ns))) {
            _failed = true;
            return false;
        }
        _last_ref_ns = ns;
        out_ns = ns;
        return true;
    }

    bool vclock::start() noexcept {
        if (_started || _starting || _failed || !_sampler)
            return false;
        _starting = true;
        uint64_t ns = 0, ep = 0;
        const bool ok = _sampler(_ctx, ns, ep);
        _starting = false;
        if (!ok) {
            _failed = true;
            return false;
        }
        _origin_ns = ns;
        _last_ref_ns = ns;
        _paused_at_ns = 0;
        _accumulated_pause_ns = 0;
        _epoch = ep;
        _started = true;
        _paused = false;
        return true;
    }

    bool vclock::pause() noexcept {
        if (!_started || _failed)
            return false;
        if (_paused)
            return true;
        uint64_t ns = 0;
        if (!sample_checked(ns)) {
            _failed = true;
            return false;
        }
        _last_ref_ns = ns;
        _paused_at_ns = ns;
        _paused = true;
        return true;
    }

    bool vclock::resume() noexcept {
        if (!_started || _failed)
            return false;
        if (!_paused)
            return true;
        uint64_t ns = 0;
        if (!sample_checked(ns)) {
            _failed = true;
            return false;
        }
        if (_freeze_on_pause && ns >= _paused_at_ns) {
            _accumulated_pause_ns += (ns - _paused_at_ns);
        }
        _last_ref_ns = ns;
        _paused = false;
        return true;
    }

    bool vclock::now_ns(uint64_t &out_ns) const noexcept {
        if (!_started || _failed)
            return false;
        uint64_t ref = 0;
        if (_paused && _freeze_on_pause) {
            ref = _paused_at_ns;
        } else {
            if (!sample_checked(ref))
                return false;
        }
        const uint64_t delta = ref - _origin_ns;
        if (delta < _accumulated_pause_ns)
            return false;
        out_ns = delta - _accumulated_pause_ns;
        return true;
    }

}  // namespace syle
