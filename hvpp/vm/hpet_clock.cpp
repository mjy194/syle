#include "../hv/clock_source.h"
#include "hpet_runtime.h"

namespace {
    bool hpet_guard_available(hpet_access_guard &guard) noexcept {
        if (guard.busy || guard.failed) {
            guard.failed = true;
            return false;
        }
        return true;
    }
}  // namespace

bool syle_hpet_tick(hpet_device *state, hpet_access_guard *guard, hpet_delivery *delivery, uint64_t now, void *ctx,
                    bool (*pulse)(void *)) {
    return hpet_guard_available(*guard) && hpet_poll_deliver(state, delivery, now, ctx, pulse);
}

bool syle_hpet_timed_access(hpet_device *state, hpet_access_guard *guard, const syle_hpet_clock_io *io, unsigned off,
                            unsigned width, bool write, uint64_t value, void *ctx, bool (*commit)(void *, uint64_t)) {
    if (!hpet_guard_available(*guard))
        return false;
    if (io->observed)
        *io->observed = true;
    if ((width != 4 && width != 8) || (off & (width - 1)) || off > 4096 - width)
        return false;
    const auto &clock = *io->source;
    lhc_sample sample;
    if (!clock.sample(clock.ctx, &sample) || sample.epoch != io->epoch || sample.cpu != clock.properties.cpu ||
        sample.tsc < io->reference || sample.tsc - io->reference > clock.max_gap)
        return false;
    if (io->tick && !io->tick(io->ctx, sample.tsc))
        return false;
    return hpet_access_commit(state, guard, sample.tsc, off, width, write, value, ctx, commit);
}
