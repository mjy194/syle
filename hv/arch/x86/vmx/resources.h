#ifndef SYLE_VMX_RESOURCES_H
#define SYLE_VMX_RESOURCES_H
#include <stdbool.h>
#include <stdint.h>
/* Owned by one pinned host CPU. The region stays allocated until VMXOFF. */
struct vmx_cpu_resource {
    uint64_t page;
    bool active;
};
/* Owned by one vCPU, with an EPT context supplied by its VM. detached is a
 * teardown receipt, not permission to enter: VMCLEAR loses launch state.
 * A failed clear/invalidation must retain this object and its backing pages. */
struct vmx_vmcs_resource {
    uint64_t page, eptp;
    bool detached;
    bool borrowed;
};
#endif
