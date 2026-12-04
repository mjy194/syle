#ifndef SYLE_HV_INSTANCE_H
#define SYLE_HV_INSTANCE_H
#include "../../hvpp/vm/guest_control.h"

#include "../../hvpp/hv/instance.h"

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
