#ifndef SYLE_GUEST_PMU_H
#define SYLE_GUEST_PMU_H
#include <stdbool.h>
#include <stdint.h>

#include "../../../hv/abi/arch_state.h"

#ifdef __cplusplus
    extern "C" {
#endif

    /* Two 40-bit programmable PMCs. Architectural events 0 and 1 are core
     * cycles and instructions retired. All other architectural events are masked. */
#define GPM_CPUID_EAX (2u | (GPM_COUNTERS << 8) | (40u << 16) | (7u << 24))
#define GPM_CPUID_EBX 0x7cu

    bool gpm_rdpmc(const struct guest_pmu *p, bool available, uint32_t index, unsigned cpl, uint64_t cr4,
                   uint64_t *value);

    enum gpm_instruction_result { GPM_INSTRUCTION_REJECTED, GPM_INSTRUCTION_GP, GPM_INSTRUCTION_COMMITTED };

    /* Caller owns the CPU exclusively and fail-stops after a rejected hardware commit.
     * Counter outputs precede VMCS writes, preserving the native execution contract. */
    enum gpm_instruction_result gpm_retire_rdpmc(const struct guest_pmu *, bool available, uint64_t gpr[15],
                                                 unsigned cpl, uint64_t cr4, uint64_t rip, uint64_t length,
                                                 uint64_t flags, bool clear_rf, void *context,
                                                 bool (*write)(void *, uint32_t, uint64_t));

    enum gpm_result { GPM_UNKNOWN, GPM_OK, GPM_GP };

    enum gpm_result gpm_msr(struct guest_pmu *p, uint32_t msr, bool write, uint64_t *v);
    /* The Windows compatibility profile retains GLOBAL_CTRL as per-vCPU
     * software state even when this domain has no hardware counting backend. */
    enum gpm_result gpm_guest_msr(struct guest_pmu *p, bool counting, uint32_t msr, bool write, uint64_t *value);

    /* Only allow known architectural event encodings on the physical PMC.
     * INT is handled against the virtual counter width, never on the host. */

#ifdef __cplusplus
    }
#endif

#endif
