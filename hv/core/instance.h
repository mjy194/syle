#ifndef SYLE_HV_INSTANCE_H
#define SYLE_HV_INSTANCE_H
#include "../../hvpp/vm/guest_control.h"
#include "../../hvpp/hv/abi/instance.h"

#ifdef __cplusplus
extern "C" {
#endif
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
#ifdef __cplusplus
}
#endif
#endif
