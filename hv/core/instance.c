#include "instance.h"

bool hv_instance_init(struct hv_instance *instance, uint64_t owner,
                      const struct guest_backend *backend, void *context) {
    return hv_instance_init_resources(instance, owner, backend, context, 0, 0);
}

bool hv_instance_init_resources(struct hv_instance *instance, uint64_t owner,
    const struct guest_backend *backend, void *context,
    const struct hv_instance_resources *resources, void *resource_context) {
    if (!instance || instance->phase != HV_INSTANCE_EMPTY || instance->transitioning ||
        instance->resources_owned ||
        !owner || !backend || !backend->prepare || !backend->start ||
        !backend->stop || !backend->release ||
        (resources && (!resources->acquire || !resources->release)))
        return false;
    uint64_t generation = instance->vm.generation;
    guest_control_init(&instance->vm, owner, backend, context);
    instance->vm.generation = generation;
    instance->resources = resources ? *resources : (struct hv_instance_resources){0};
    instance->resource_context = resource_context;
    instance->phase = HV_INSTANCE_DISABLED;
    return true;
}

int64_t hv_instance_enable(struct hv_instance *instance) {
    if (!instance) return -SYLE_GUEST_EINVAL;
    if (instance->transitioning || instance->vm.busy) return -SYLE_GUEST_EBUSY;
    if (instance->phase == HV_INSTANCE_DRAINING) return -SYLE_GUEST_EQUARANTINED;
    if (instance->phase == HV_INSTANCE_EMPTY) return -SYLE_GUEST_ENOTSUP;
    if (instance->phase == HV_INSTANCE_ENABLED) return 0;
    if (instance->resources.acquire) {
        instance->transitioning = true;
        instance->resources_owned = true;
        int result = instance->resources.acquire(instance->resource_context);
        instance->transitioning = false;
        if (result) {
            instance->phase = HV_INSTANCE_DRAINING;
            return -SYLE_GUEST_EQUARANTINED;
        }
    }
    instance->phase = HV_INSTANCE_ENABLED;
    return 0;
}

int64_t hv_instance_disable(struct hv_instance *instance) {
    if (!instance) return -SYLE_GUEST_EINVAL;
    if (instance->transitioning || instance->vm.busy) return -SYLE_GUEST_EBUSY;
    if (instance->phase == HV_INSTANCE_EMPTY || instance->phase == HV_INSTANCE_DISABLED)
        return 0;
    instance->transitioning = true;
    instance->phase = HV_INSTANCE_DRAINING;
    int64_t result = guest_control_call(&instance->vm, instance->vm.manager,
                                      SYLE_GUEST_REAP, 0, 0);
    if (!result && instance->resources_owned) {
        if (instance->resources.release(instance->resource_context))
            result = -SYLE_GUEST_EQUARANTINED;
        else instance->resources_owned = false;
    }
    if (!result) instance->phase = HV_INSTANCE_DISABLED;
    instance->transitioning = false;
    return result;
}

int64_t hv_instance_release(struct hv_instance *instance) {
    int64_t result = hv_instance_disable(instance);
    if (result) return result;
    uint64_t generation = instance->vm.generation;
    instance->vm = (struct guest_control){ .generation = generation };
    instance->resources = (struct hv_instance_resources){0};
    instance->resource_context = 0;
    instance->phase = HV_INSTANCE_EMPTY;
    return 0;
}

int64_t hv_instance_call(struct hv_instance *instance, uint64_t owner,
                        uint64_t operation, uint64_t handle, uint64_t argument) {
    if (!instance || !owner || owner != instance->vm.manager) return -SYLE_GUEST_EPERM;
    if (instance->transitioning) return -SYLE_GUEST_EBUSY;
    if (instance->phase == HV_INSTANCE_DRAINING) return -SYLE_GUEST_EQUARANTINED;
    if (instance->phase != HV_INSTANCE_ENABLED) return -SYLE_GUEST_ENOTSUP;
    return guest_control_call(&instance->vm, owner, operation, handle, argument);
}

/* The bootstrap manager uses the same instance operations as later clients.
 * Registration may occur after userspace starts, while the instance is empty.
 * Closing the manager permanently revokes its identity. */
static struct hv_instance management = { .vm.manager = 1 };
static bool manager_closed;

bool hv_management_bind(const struct guest_backend *backend, void *context) {
    if (!hv_management_register(backend, context, 0, 0)) return false;
    return hv_instance_enable(&management) == 0;
}

bool hv_management_register(const struct guest_backend *backend, void *context,
    const struct hv_instance_resources *resources, void *resource_context) {
    return !manager_closed && hv_instance_init_resources(&management, 1, backend,
        context, resources, resource_context);
}

int64_t hv_enable(void) { return hv_instance_enable(&management); }
int64_t hv_disable(void) { return hv_instance_disable(&management); }

int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    return hv_instance_call(&management, 1, operation, handle, argument);
}

int64_t hv_management_exit(void) {
    if (manager_closed) return -SYLE_GUEST_EPERM;
    int64_t result = hv_instance_release(&management);
    if (!result) manager_closed = true;
    return result;
}

bool hv_management_powered_off(void) {
    return management.phase == HV_INSTANCE_ENABLED &&
           management.vm.state == SYLE_GUEST_POWERED_OFF;
}
