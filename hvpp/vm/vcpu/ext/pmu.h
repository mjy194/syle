#ifndef SYLE_GUEST_PMU_H
#define SYLE_GUEST_PMU_H
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Two 40-bit programmable PMCs. Architectural events 0 and 1 are core
     * cycles and instructions retired. All other architectural events are masked. */
#define GPM_COUNTERS 2u
#define GPM_MASK ((UINT64_C(1) << 40) - 1)
#define GPM_GLOBAL_MASK ((1u << GPM_COUNTERS) - 1)
#define GPM_CPUID_EAX (2u | (GPM_COUNTERS << 8) | (40u << 16) | (7u << 24))
#define GPM_CPUID_EBX 0x7cu

    struct guest_pmu {
            uint64_t counter[GPM_COUNTERS];
            uint32_t select[GPM_COUNTERS], global, status;
            bool pmi;
    };

    bool gpm_rdpmc(const struct guest_pmu *p, bool available, uint32_t index, unsigned cpl, uint64_t cr4,
                   uint64_t *value);

    enum gpm_result { GPM_UNKNOWN, GPM_OK, GPM_GP };

    void gpm_reset(struct guest_pmu *p);
    bool gpm_valid_global(uint64_t value);
    enum gpm_result gpm_msr(struct guest_pmu *p, uint32_t msr, bool write, uint64_t *v);
    /* The Windows compatibility profile retains GLOBAL_CTRL as per-vCPU
     * software state even when this domain has no hardware counting backend. */
    enum gpm_result gpm_guest_msr(struct guest_pmu *p, bool counting, uint32_t msr, bool write, uint64_t *value);

    /* Only allow known architectural event encodings on the physical PMC.
     * INT is handled against the virtual counter width, never on the host. */
    uint32_t gpm_event(const struct guest_pmu *p, unsigned i);
    void gpm_account(struct guest_pmu *p, unsigned i, uint64_t delta);
#ifdef __cplusplus
    }
#endif

#endif
