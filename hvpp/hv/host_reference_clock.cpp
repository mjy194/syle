#include "host_reference_clock.hpp"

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
