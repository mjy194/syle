#ifndef SYLE_VM_DEBUG_PF_EXIT_H
#define SYLE_VM_DEBUG_PF_EXIT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct firmware_vcpu_execution;

    struct syle_debug_pf_ops {
            bool (*read)(uint32_t, uint64_t *);
            bool (*write)(void *, uint32_t, uint64_t);
            bool (*armed)(void);
            void (*stop)(unsigned, struct firmware_vcpu_execution *, uint64_t address, uint64_t error);
    };

    bool syle_debug_pf_exit(unsigned, struct firmware_vcpu_execution *, uint64_t, const struct syle_debug_pf_ops *);
#ifdef __cplusplus
}
#endif

#endif
