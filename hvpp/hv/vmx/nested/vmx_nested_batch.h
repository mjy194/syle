#ifndef SYLE_HV_VMX_NESTED_BATCH_H
#define SYLE_HV_VMX_NESTED_BATCH_H
#include <stdint.h>

#ifndef SYLE_VMX_NESTED_MAX_FIELDS
#define SYLE_VMX_NESTED_MAX_FIELDS 96u
#endif

struct nested_vmcs_batch {
        struct {
                uint32_t field;
                uint64_t value;
        } entry[SYLE_VMX_NESTED_MAX_FIELDS];

        unsigned count;
};

#endif
