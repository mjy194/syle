#ifndef SYLE_CPU_INSTRUCTIONS_H
#define SYLE_CPU_INSTRUCTIONS_H
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    struct cpu_instruction {
            uint64_t *gpr;
            uint64_t rip, length, qualification, reason, cr4;
    };

    struct cpu_instruction_io {
            void *context;
            bool (*read)(void *, uint32_t, uint64_t *);
            bool (*write)(void *, uint32_t, uint64_t);
            bool (*gp)(void *);
    };

    struct cpu_cpuid_result {
            uint32_t a, b, c, d;
    };

    bool cpu_instruction_cpuid(const struct cpu_instruction *, const struct cpu_instruction_io *,
                               bool (*query)(void *, uint32_t, uint32_t, struct cpu_cpuid_result *));

    struct cpu_tsc_binding {
            uint64_t origin;
            uint64_t *adjustment;
            bool (*sample)(void *, uint64_t *);
    };

    bool cpu_instruction_tsc(const struct cpu_instruction *, const struct cpu_instruction_io *,
                             const struct cpu_tsc_binding *);

    enum cpu_msr_model_result { CPU_MSR_UNKNOWN, CPU_MSR_VALID, CPU_MSR_GP, CPU_MSR_FAILED };

    struct cpu_msr_binding {
            bool extended;
            uint64_t efer, apic_base;
            enum cpu_msr_model_result (*model)(void *, uint32_t, bool, uint64_t *);
            bool (*extended_supported)(void *, uint32_t);
            bool (*extended_access)(void *, const struct cpu_instruction *);
            bool (*microcode)(void *, const struct cpu_instruction *);
            bool (*platform_id)(void *, uint64_t *);
            bool (*write_efer)(void *, uint64_t);
    };

    bool cpu_instruction_msr(const struct cpu_instruction *, const struct cpu_instruction_io *,
                             const struct cpu_msr_binding *);

    struct cpu_nested_binding {
            bool (*read_msr)(void *, const struct cpu_instruction *);
            bool (*instruction)(void *, const struct cpu_instruction *, uint64_t flags);
    };

    bool cpu_instruction_nested(const struct cpu_instruction *, const struct cpu_instruction_io *,
                                const struct cpu_nested_binding *);
/* Exclusive resident CPU; adapters latch failure and stop after any false return.
 * Query/model callbacks supply profile policy. No callback may reenter the CPU.
 * Hardware and GPR publication order preserves the original instruction path. */
#ifdef __cplusplus
    }
#endif

#endif
