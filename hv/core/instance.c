#include "instance.h"

/* Compatibility for callers that provide a C hv_instance record. Production
 * hv_management_* owns the C++ vmm in core/vmm.cpp and never enters a second
 * C lifecycle implementation. Both forms execute the same C++ policies. */
extern bool syle_vmm_initialize(struct hv_instance *, uint64_t,
    const struct guest_backend *, void *, const struct hv_instance_resources *, void *);
extern int64_t syle_vmm_enable(struct hv_instance *);
extern int64_t syle_vmm_disable(struct hv_instance *);
extern int64_t syle_vmm_release(struct hv_instance *);
extern int64_t syle_vmm_call(struct hv_instance *, uint64_t, uint64_t, uint64_t, uint64_t);

bool hv_instance_init(struct hv_instance *instance, uint64_t owner,
                      const struct guest_backend *backend, void *context) {
    return syle_vmm_initialize(instance, owner, backend, context, 0, 0);
}
bool hv_instance_init_resources(struct hv_instance *instance, uint64_t owner,
    const struct guest_backend *backend, void *context,
    const struct hv_instance_resources *resources, void *resource_context) {
    return syle_vmm_initialize(instance, owner, backend, context, resources, resource_context);
}
int64_t hv_instance_enable(struct hv_instance *instance) { return syle_vmm_enable(instance); }
int64_t hv_instance_disable(struct hv_instance *instance) { return syle_vmm_disable(instance); }
int64_t hv_instance_release(struct hv_instance *instance) { return syle_vmm_release(instance); }
int64_t hv_instance_call(struct hv_instance *instance, uint64_t owner,
                        uint64_t operation, uint64_t handle, uint64_t argument) {
    return syle_vmm_call(instance, owner, operation, handle, argument);
}
