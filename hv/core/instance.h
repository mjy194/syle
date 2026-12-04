#ifndef SYLE_HV_INSTANCE_H
#define SYLE_HV_INSTANCE_H
#include "../../hvpp/vm/guest_control.h"

enum hv_instance_phase {
    HV_INSTANCE_EMPTY,
    HV_INSTANCE_DISABLED,
    HV_INSTANCE_ENABLED,
    HV_INSTANCE_DRAINING
};
/* Instance-owned host resources (for example a pinned CPU virtualization
 * pool), independent of a VM. acquire/release return zero on success and
 * restore a safe host context even on failure. A failed acquire may retain
 * partial resources: release must reconcile them. release runs only after
 * VM teardown succeeds and must support retry after partial cleanup.
 * Callbacks/context remain valid and immutable until instance release. */
struct hv_instance_resources {
    int (*acquire)(void *context);
    int (*release)(void *context);
};
/* An instance-owned service with stable storage, currently the firmware memory
 * domain. drain returns zero only when its dependent VM resources are closed.
 * It runs after VM teardown and before the physical CPU resource release.
 * Failure retains this registration and all remaining resources for retry. */
struct hv_instance_service {
    int (*drain)(void *context);
};
/* Zero-initialize once. Keep this storage across release/reinitialization so
 * generations cannot be reused. One serialized management CPU owns an instance.
 * VM backend and instance resource callbacks must have explicit, disjoint
 * cleanup responsibilities. Legacy backends may still own CPU resources
 * with the VM when no instance resource callbacks are installed. */
struct hv_instance {
    struct guest_control vm;
    struct hv_instance_resources resources;
    void *resource_context;
    bool resources_owned;
    enum hv_instance_phase phase;
    bool transitioning;
    struct hv_instance_service service;
    void *service_context;
    bool service_registered;
};
#ifdef __cplusplus
extern "C" {
#endif
bool hv_instance_init(struct hv_instance *, uint64_t owner,
                      const struct guest_backend *, void *context);
bool hv_instance_init_resources(struct hv_instance *, uint64_t owner,
    const struct guest_backend *, void *context,
    const struct hv_instance_resources *, void *resource_context);
/* Register the real management instance without acquiring resources or
 * admitting VM calls. hv_enable performs acquisition; its failure leaves the
 * registered instance reachable through hv_disable/hv_management_exit for
 * cleanup. Registration cannot replace a live or draining instance. */
bool hv_management_register(const struct guest_backend *, void *context,
    const struct hv_instance_resources *, void *resource_context);
/* Trusted backend integration, not a userspace operation. Register before the
 * service acquires resources, including from the sole VM's prepare callback.
 * Same callback/context may register again; a different live service cannot
 * replace it. The service and context remain valid until instance release.
 * On success hv_identity names the stable owning C++ hv, not a temporary view.
 * Failure leaves the output untouched. Only one service is supported here. */
bool hv_management_register_service(const struct hv_instance_service *, void *context,
                                    const void **hv_identity);
int64_t hv_instance_enable(struct hv_instance *);
int64_t hv_instance_disable(struct hv_instance *);
int64_t hv_instance_release(struct hv_instance *);
int64_t hv_instance_call(struct hv_instance *, uint64_t owner,
                        uint64_t operation, uint64_t handle, uint64_t argument);
#ifdef __cplusplus
}
#endif
#endif
