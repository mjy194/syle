#include "reference_clock.h"

static bool fallback_sample(const struct firmware_reference_clock *clock, struct lhc_sample *sample) {
    const struct lhcr_source *source = &clock->fallback;
    return source->sample(source->ctx, sample) && sample->cpu == source->properties.cpu &&
           sample->epoch == source->properties.epoch && sample->tsc >= clock->last;
}

bool frc_sample(void *arg, struct lhc_sample *sample) {
    auto *clock = static_cast<struct firmware_reference_clock *>(arg);
    if (!clock || clock->closing || !sample || !clock->fallback.sample || !clock->read)
        return false;
    const struct lhcr_source *slow = &clock->fallback;
    struct firmware_reference_sample ref;
    uint32_t seq = clock->read(clock, &ref);
    if (seq && ref.ticks >= clock->last) {
        if (clock->verified_sequence != seq) {
            struct lhc_sample before, after;
            clock->verified_sequence = 0;
            if (!fallback_sample(clock, &before))
                return false;
            seq = clock->read(clock, &ref);
            if (!fallback_sample(clock, &after) || after.tsc < before.tsc)
                return false;
            if (!seq || ref.ticks < before.tsc || ref.ticks > after.tsc || ref.ticks < clock->last) {
                clock->verified_sequence = 0;
                *sample = after;
                clock->last = after.tsc;
                return true;
            }
            /* The reference page uses 64 fractional bits, VMX uses 48. Anchor the
             * rounded multiplier to the same verified reference sample on every CPU. */
            const uint64_t multiplier = (ref.scale >> 16) + ((ref.scale & 0xffff) >= 0x8000);
            clock->vmx_multiplier = multiplier;
            clock->vmx_offset = ref.ticks - (uint64_t)(((__uint128_t)ref.tsc * multiplier) >> 48);
            clock->verified_sequence = seq;
        }
        *sample = (struct lhc_sample){ref.ticks, slow->properties.epoch, slow->properties.cpu};
        clock->last = ref.ticks;
        clock->fast_reads++;
        return true;
    }
    /* Sequence zero is expected before the outer hypervisor publishes the
     * page. It can also invalidate the conversion while updating the clock. */
    clock->verified_sequence = 0;
    struct lhc_sample fallback;
    if (!fallback_sample(clock, &fallback))
        return false;
    *sample = fallback;
    clock->last = fallback.tsc;
    return true;
}

bool frc_page_start(struct firmware_reference_clock *clock, struct lhcr_source *source, uint64_t last,
                    const struct firmware_reference_clock_ops *ops) {
    if (!clock || !source || !source->sample || !ops || !ops->allocate || !ops->map || !ops->write || !ops->release ||
        !ops->read)
        return false;
    if (clock->page || clock->view || clock->verified_sequence || clock->closing || source->sample == frc_sample)
        return false;
    uint64_t page = ops->allocate();
    if (!page)
        return true;
    clock->page = page;
    auto *view = static_cast<uint8_t *>(ops->map(page));
    if (!view)
        return frc_stop(clock, source, ops);
    for (unsigned i = 0; i < 4096; i++)
        view[i] = 0;
    /* A failed register write still requires confirmed detach before freeing. */
    clock->attached = true;
    if (!ops->write(page | 1u))
        return frc_stop(clock, source, ops);
    clock->read = ops->read;
    clock->fallback = *source;
    clock->view = (const struct syle_hv_tsc_page *)view;
    clock->last = last;
    source->sample = frc_sample;
    source->ctx = clock;
    return true;
}

bool frc_stop(struct firmware_reference_clock *clock, struct lhcr_source *source,
              const struct firmware_reference_clock_ops *ops) {
    if (!clock || !source || !ops || !ops->write || !ops->release)
        return false;
    clock->closing = true;
    if (clock->attached) {
        if (!ops->write(0))
            return false;
        clock->attached = false;
    }
    if (clock->page && !ops->release(clock->page))
        return false;
    if (source->sample == frc_sample && source->ctx == clock)
        *source = clock->fallback;
    *clock = firmware_reference_clock{};
    return true;
}
