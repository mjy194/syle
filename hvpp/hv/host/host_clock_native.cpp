#include "host_clock_hv.h"

extern "C" {
bool lvn_read_clock_reference(uint64_t *);
void log_text(const char *);
void log_hex(uint64_t);
}

namespace {

lhch_context hv_context{};

bool host_cpuid(void *, uint32_t leaf, uint32_t r[4]) noexcept {
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
    return true;
}

bool host_reference(void *, uint64_t *v) noexcept {
    return lvn_read_clock_reference(v);
}

/* Bare-metal / non-Hv#1 fallback: Invariant TSC calibrated by CPUID.15H
 * (or CPUID.16H base MHz when crystal frequency is omitted). */
struct native_tsc_state {
    uint64_t scale;
    uint64_t last;
    bool active;
};

native_tsc_state native_tsc_clock{};

uint64_t rdtsc_serial() noexcept {
    uint32_t a = 0, d = 0;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(a), "=d"(d) : : "memory");
    return (static_cast<uint64_t>(d) << 32) | a;
}

bool native_tsc_sample(void *, lhc_sample *out) noexcept {
    if (!out || !native_tsc_clock.active || !native_tsc_clock.scale)
        return false;
    const uint64_t raw = rdtsc_serial();
    uint64_t ticks = static_cast<uint64_t>((static_cast<unsigned __int128>(raw) * native_tsc_clock.scale) >> 64);
    if (ticks < native_tsc_clock.last)
        ticks = native_tsc_clock.last;
    native_tsc_clock.last = ticks;
    *out = lhc_sample{ticks, 1, 0};
    return true;
}

bool native_tsc_admit(lhcr_source *out) noexcept {
    uint32_t r[4]{};
    host_cpuid(nullptr, 0, r);
    const uint32_t max_basic = r[0];
    host_cpuid(nullptr, 0x80000000u, r);
    if (r[0] < 0x80000007u)
        return false;
    host_cpuid(nullptr, 0x80000007u, r);
    if (!(r[3] & (1u << 8)))
        return false; /* Invariant TSC required */

    uint64_t tsc_hz = 0;
    if (max_basic >= 0x15u) {
        host_cpuid(nullptr, 0x15u, r);
        const uint32_t denom = r[0], numer = r[1], crystal = r[2];
        if (denom && numer && crystal)
            tsc_hz = (static_cast<uint64_t>(crystal) * static_cast<uint64_t>(numer)) / denom;
    }
    if (!tsc_hz && max_basic >= 0x16u) {
        host_cpuid(nullptr, 0x16u, r);
        const uint32_t base_mhz = r[0] & 0xffffu;
        if (base_mhz)
            tsc_hz = static_cast<uint64_t>(base_mhz) * UINT64_C(1000000);
    }
    if (!tsc_hz) {
        host_cpuid(nullptr, 1u, r);
        if (r[2] & (1u << 31)) {
            host_cpuid(nullptr, 0x40000000u, r);
            if (r[0] >= 0x40000010u && r[0] < 0x40000100u) {
                host_cpuid(nullptr, 0x40000010u, r);
                if (r[0])
                    tsc_hz = static_cast<uint64_t>(r[0]) * UINT64_C(1000);
            }
        }
    }
    if (tsc_hz <= UINT64_C(10000000))
        return false;

    /* Convert raw TSC to 10 MHz ticks using 64 fractional bits (same format as Hv TSC page).
     * Since tsc_hz > 10,000,000, ((10,000,000 << 64) / tsc_hz) fits in 64 bits via divq. */
    uint64_t scale = 0, rem = 0;
    __asm__ volatile("divq %2" : "=a"(scale), "=d"(rem) : "r"(tsc_hz), "a"(UINT64_C(0)), "d"(UINT64_C(10000000)));
    (void)rem;
    if (!scale)
        return false;

    native_tsc_clock.scale = scale;
    native_tsc_clock.last = 0;
    native_tsc_clock.active = true;
    lhc_sample first{};
    if (!native_tsc_sample(nullptr, &first)) {
        native_tsc_clock.active = false;
        return false;
    }

    *out = lhcr_source{
        lhc_source{UINT64_C(10000000), 1, 0, true, true},
        UINT64_C(600000000),
        &native_tsc_clock,
        native_tsc_sample,
    };
    log_text("HOST_CLOCK bare-metal CPUID.15H Invariant TSC hz=");
    log_hex(tsc_hz);
    log_text(" scale=");
    log_hex(scale);
    log_text("\n");
    return true;
}

}  // namespace

bool linux_host_clock_native_tsc_scale(uint64_t *scale_out) {
    if (!native_tsc_clock.active || !native_tsc_clock.scale)
        return false;
    if (scale_out)
        *scale_out = native_tsc_clock.scale;
    return true;
}

bool linux_host_clock_native_source(lhcr_source *out) {
    native_tsc_clock.active = false;
    native_tsc_clock.scale = 0;
    native_tsc_clock.last = 0;
    const lhch_ops ops{nullptr, host_cpuid, host_reference};
    if (lhch_admit(&hv_context, &ops, 1, out)) {
        log_text("HOST_CLOCK experimental Hv#1 reference-counter hz=");
        log_hex(out->properties.hz);
        log_text(" cpu=");
        log_hex(out->properties.cpu);
        log_text(" max_gap=");
        log_hex(out->max_gap);
        log_text("\n");
        return true;
    }
    if (native_tsc_admit(out))
        return true;
    log_text("HOST_CLOCK Hyper-V and CPUID.15H TSC admission rejected\n");
    return false;
}
