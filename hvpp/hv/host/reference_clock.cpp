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


namespace syle::hv_runtime {

    uint32_t hv_ref_read(const firmware_reference_clock &clock, firmware_reference_sample &sample) noexcept {
        const syle_hv_tsc_page *p = clock.view;
        if (!p)
            return 0u;
        const uint32_t seq = __atomic_load_n(&p->sequence, __ATOMIC_ACQUIRE);
        if (!seq)
            return 0u;
        const uint64_t scale = __atomic_load_n(&p->scale, __ATOMIC_RELAXED);
        const uint64_t offset = __atomic_load_n(&p->offset, __ATOMIC_RELAXED);
        uint32_t a = 0, d = 0;
        __asm__ volatile("lfence;rdtsc;lfence" : "=a"(a), "=d"(d) : : "memory");
        if (!scale || seq != __atomic_load_n(&p->sequence, __ATOMIC_ACQUIRE))
            return 0u;
        sample.tsc = (static_cast<uint64_t>(d) << 32) | a;
        sample.scale = scale;
        sample.ticks = static_cast<uint64_t>((static_cast<__uint128_t>(sample.tsc) * scale) >> 64) + offset;
        return seq;
    }

    bool hv_ref_sequence_valid(const firmware_reference_clock &clock, uint32_t sequence) noexcept {
        if (clock.closing || !sequence || sequence != clock.verified_sequence)
            return false;
        if (!clock.view)
            return true;
        return __atomic_load_n(&clock.view->sequence, __ATOMIC_ACQUIRE) == sequence;
    }

    bool hv_ref_start(firmware_reference_clock &clock, lhcr_source &source, uint64_t last,
                      const firmware_reference_clock_ops &ops,
                      bool (*read_ref_tsc_msr)(uint64_t *),
                      bool (*native_tsc_scale)(uint64_t *)) noexcept {
        if (clock.page || clock.view || clock.verified_sequence || clock.closing || source.sample == frc_sample)
            return false;
        uint32_t a = 0, b = 0, c = 0, d = 0;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u) : "memory");
        if (c & (1u << 31)) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x40000003u), "c"(0u) : "memory");
            uint64_t previous = 0;
            if ((a & (1u << 9)) && read_ref_tsc_msr && read_ref_tsc_msr(&previous) && !previous)
                return frc_page_start(&clock, &source, last, &ops);
        }
        uint64_t tsc_scale = 0;
        if (native_tsc_scale && native_tsc_scale(&tsc_scale)) {
            const uint64_t multiplier = (tsc_scale >> 16) + ((tsc_scale & 0xffffu) >= 0x8000u ? 1u : 0u);
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("lfence;rdtsc;lfence" : "=a"(lo), "=d"(hi) : : "memory");
            const uint64_t tsc = (static_cast<uint64_t>(hi) << 32) | lo;
            const uint64_t ticks = static_cast<uint64_t>((static_cast<__uint128_t>(tsc) * tsc_scale) >> 64);
            clock.vmx_multiplier = multiplier;
            clock.vmx_offset = ticks - static_cast<uint64_t>((static_cast<__uint128_t>(tsc) * multiplier) >> 48);
            clock.view = nullptr;
            clock.page = 0;
            clock.last = last;
            clock.verified_sequence = 1u;
        }
        return true;
    }

    bool hv_ref_stop(firmware_reference_clock &clock, lhcr_source &source,
                     const firmware_reference_clock_ops &ops) noexcept {
        return frc_stop(&clock, &source, &ops);
    }

}  // namespace syle::hv_runtime

extern "C" uint32_t syle_hv_ref_read(const struct firmware_reference_clock *clock,
                                     struct firmware_reference_sample *sample) {
    return (clock && sample) ? syle::hv_runtime::hv_ref_read(*clock, *sample) : 0u;
}

extern "C" bool syle_hv_ref_sequence_valid(const struct firmware_reference_clock *clock, uint32_t sequence) {
    return clock ? syle::hv_runtime::hv_ref_sequence_valid(*clock, sequence) : false;
}

extern "C" bool syle_hv_ref_start(struct firmware_reference_clock *clock, struct lhcr_source *source, uint64_t last,
                                  const struct firmware_reference_clock_ops *ops,
                                  bool (*read_ref_tsc_msr)(uint64_t *),
                                  bool (*native_tsc_scale)(uint64_t *)) {
    return (clock && source && ops)
               ? syle::hv_runtime::hv_ref_start(*clock, *source, last, *ops, read_ref_tsc_msr, native_tsc_scale)
               : false;
}

extern "C" bool syle_hv_ref_stop(struct firmware_reference_clock *clock, struct lhcr_source *source,
                                 const struct firmware_reference_clock_ops *ops) {
    return (clock && source && ops) ? syle::hv_runtime::hv_ref_stop(*clock, *source, *ops) : false;
}
