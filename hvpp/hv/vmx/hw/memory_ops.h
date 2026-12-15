#ifndef SYLE_HV_MEMORY_OPS_H
#define SYLE_HV_MEMORY_OPS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum syle_page_role {
    SYLE_PAGE_ROLE_GUEST_RAM = 0,
    SYLE_PAGE_ROLE_STAGE2_TABLE = 1,
    SYLE_PAGE_ROLE_HOST_VIRT_AREA = 2,
    SYLE_PAGE_ROLE_VCPU_CONTROL_BLOCK = 3
};

enum sg_memory_role {
    SG_MEMORY_RAM = SYLE_PAGE_ROLE_GUEST_RAM,
    SG_MEMORY_EPT = SYLE_PAGE_ROLE_STAGE2_TABLE,
    SG_MEMORY_VMXON = SYLE_PAGE_ROLE_HOST_VIRT_AREA,
    SG_MEMORY_VMCS = SYLE_PAGE_ROLE_VCPU_CONTROL_BLOCK
};

typedef uint64_t (*sg_allocate_role_fn)(void *, enum sg_memory_role);

struct sg_memory_ops {
    void *context;
    uint64_t (*allocate)(void *);
    bool (*release)(void *, uint64_t);
    void *(*map)(void *, uint64_t);
    bool (*writeback)(void *, uint64_t);
};

#ifdef __cplusplus
}
#endif
#endif /* SYLE_HV_MEMORY_OPS_H */
