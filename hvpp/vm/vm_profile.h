#ifndef SYLE_VM_PROFILE_H
#define SYLE_VM_PROFILE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Explicit ACPI table profile served over fw_cfg (decouples VM devices from Guest OS macros). */
enum syle_acpi_profile {
    SYLE_ACPI_PROFILE_MINIMAL = 0,
    SYLE_ACPI_PROFILE_FULL_PC = 1,
};

struct syle_vm_profile {
    enum syle_acpi_profile acpi_profile;
    bool hpet_irq_routing;
    bool io_latency_telemetry;
    bool dr6_single_step;
};

#ifdef __cplusplus
}
#endif
#endif /* SYLE_VM_PROFILE_H */
