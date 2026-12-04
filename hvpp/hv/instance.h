#ifndef SYLE_HV_INSTANCE_TYPES_H
#define SYLE_HV_INSTANCE_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

#define SYLE_HV_EQUARANTINED 8

    enum hv_instance_phase {
        HV_INSTANCE_EMPTY,
        HV_INSTANCE_DISABLED,
        HV_INSTANCE_ENABLED,
        HV_INSTANCE_DRAINING
    };

    /* Instance-owned host resources (e.g., pinned CPU virtualization pool), independent of any VM. */
    struct hv_instance_resources {
            int (*acquire)(void *context);
            int (*release)(void *context);
    };

    /* Instance-owned service with stable storage (e.g., firmware memory domain). */
    struct hv_instance_service {
            int (*drain)(void *context);
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_INSTANCE_TYPES_H */
