#include "../core/instance.h"
#include <assert.h>
#include <stdio.h>
#include <limits.h>

struct backend_state {
    struct hv_instance *instance;
    bool allocated, running, fail_prepare, fail_stop, fail_release;
    unsigned prepares, stops, releases;
};
static int prepare(void *context, uint64_t profile) {
    struct backend_state *state = context;
    assert(profile == SYLE_GUEST_BOOT_PROFILE && !state->allocated);
    assert(hv_instance_disable(state->instance) == -SYLE_GUEST_EBUSY);
    state->allocated = true;
    ++state->prepares;
    return state->fail_prepare;
}
static int start(void *context) {
    struct backend_state *state = context;
    assert(state->allocated);
    state->running = true;
    return 0;
}
static int stop(void *context) {
    struct backend_state *state = context;
    ++state->stops;
    assert(hv_instance_enable(state->instance) == -SYLE_GUEST_EBUSY);
    if (state->fail_stop) return 1;
    state->running = false;
    return 0;
}
static int release(void *context) {
    struct backend_state *state = context;
    ++state->releases;
    assert(!state->running);
    if (state->fail_release) return 1;
    state->allocated = false;
    return 0;
}
static const struct guest_backend backend = {
    .prepare = prepare, .start = start, .stop = stop, .release = release
};
static int64_t create(struct hv_instance *instance, uint64_t owner) {
    return hv_instance_call(instance, owner, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
}
struct host_resources {
    struct hv_instance *instance;
    struct backend_state *vm;
    bool allocated, fail_acquire, fail_release;
    unsigned acquires, releases;
};
static void resource_reentry(struct host_resources *s) {
    assert(hv_instance_enable(s->instance) == -SYLE_GUEST_EBUSY);
    assert(hv_instance_disable(s->instance) == -SYLE_GUEST_EBUSY);
    assert(hv_instance_release(s->instance) == -SYLE_GUEST_EBUSY);
    assert(create(s->instance, 17) == -SYLE_GUEST_EBUSY);
}
static int acquire_resources(void *context) {
    struct host_resources *s = context;
    resource_reentry(s);
    assert(s->instance->resources_owned && !s->allocated);
    s->allocated = true;
    s->acquires++;
    return s->fail_acquire;
}
static int release_resources(void *context) {
    struct host_resources *s = context;
    resource_reentry(s);
    assert(!s->vm->allocated && !s->vm->running && s->allocated);
    s->releases++;
    if (s->fail_release) return 1;
    s->allocated = false;
    return 0;
}
static void test_resources(void) {
    struct hv_instance instance = {0};
    struct backend_state vm = {.instance = &instance};
    struct host_resources host = {.instance = &instance, .vm = &vm};
    const struct hv_instance_resources resources = {acquire_resources, release_resources};
    const struct hv_instance_resources incomplete = {.acquire = acquire_resources};
    assert(!hv_instance_init_resources(&instance, 17, &backend, &vm, &incomplete, &host));
    assert(hv_instance_init_resources(&instance, 17, &backend, &vm, &resources, &host));
    assert(hv_instance_enable(&instance) == 0 && host.acquires == 1);
    assert(hv_instance_enable(&instance) == 0 && host.acquires == 1);
    int64_t handle = create(&instance, 17);
    assert(handle > 0);
    assert(hv_instance_call(&instance, 17, SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(host.allocated && !host.releases && !vm.allocated);
    int64_t next = create(&instance, 17);
    assert(next > handle && host.acquires == 1);
    assert(hv_instance_call(&instance, 17, SYLE_GUEST_START, next, 0) == 0);
    vm.fail_stop = true;
    assert(hv_instance_disable(&instance) == -SYLE_GUEST_EQUARANTINED);
    assert(vm.running && host.allocated && !host.releases);
    vm.fail_stop = false;
    vm.fail_release = true;
    assert(hv_instance_disable(&instance) == -SYLE_GUEST_EQUARANTINED);
    assert(vm.allocated && host.allocated && !host.releases);
    vm.fail_release = false; host.fail_release = true;
    assert(hv_instance_disable(&instance) == -SYLE_GUEST_EQUARANTINED);
    assert(!vm.allocated && host.allocated && instance.resources_owned);
    assert(instance.phase == HV_INSTANCE_DRAINING);
    unsigned vm_releases = vm.releases;
    assert(create(&instance, 17) == -SYLE_GUEST_EQUARANTINED);
    assert(hv_instance_enable(&instance) == -SYLE_GUEST_EQUARANTINED);
    host.fail_release = false;
    assert(hv_instance_disable(&instance) == 0 && !host.allocated && !instance.resources_owned);
    assert(vm.releases == vm_releases && host.releases == 2);
    assert(hv_instance_disable(&instance) == 0 && host.releases == 2);
    /* Partial instance acquisition needs cleanup even when no VM existed. */
    host.fail_acquire = true;
    assert(hv_instance_enable(&instance) == -SYLE_GUEST_EQUARANTINED);
    assert(host.allocated && instance.resources_owned);
    assert(hv_instance_release(&instance) == 0 && !host.allocated);
    assert(instance.phase == HV_INSTANCE_EMPTY && !instance.resources.acquire && !instance.resource_context);
    assert(hv_instance_init_resources(&instance, 17, &backend, &vm, &resources, &host));
    host.fail_acquire = false;
    assert(hv_instance_enable(&instance) == 0);
    assert(create(&instance, 17) > handle);
    assert(hv_instance_release(&instance) == 0 && !host.allocated);
}
int main(void) {
    test_resources();
    struct hv_instance a = {0}, b = {0};
    struct backend_state first = {.instance = &a}, second = {.instance = &b};
    assert(hv_instance_enable(&a) == -SYLE_GUEST_ENOTSUP);
    assert(hv_instance_init(&a, 7, &backend, &first));
    assert(create(&a, 7) == -SYLE_GUEST_ENOTSUP);
    assert(hv_instance_enable(&a) == 0 && hv_instance_enable(&a) == 0);
    int64_t old = create(&a, 7);
    assert(old > 0 && first.allocated);
    assert(!hv_instance_init(&a, 8, &backend, &second));
    assert(create(&a, 8) == -SYLE_GUEST_EPERM);
    assert(hv_instance_call(&a, 7, SYLE_GUEST_START, old, 0) == 0);

    assert(hv_instance_init(&b, 8, &backend, &second));
    assert(hv_instance_enable(&b) == 0 && create(&b, 8) > 0);
    first.fail_stop = true;
    assert(hv_instance_disable(&a) == -SYLE_GUEST_EQUARANTINED);
    assert(first.allocated && first.running && second.allocated);
    assert(a.phase == HV_INSTANCE_DRAINING && b.phase == HV_INSTANCE_ENABLED);
    assert(hv_instance_enable(&a) == -SYLE_GUEST_EQUARANTINED);
    assert(create(&a, 7) == -SYLE_GUEST_EQUARANTINED);
    assert(!hv_instance_init(&a, 7, &backend, &first));
    first.fail_stop = false;
    first.fail_release = true;
    assert(hv_instance_release(&a) == -SYLE_GUEST_EQUARANTINED);
    assert(first.allocated && !first.running);
    first.fail_release = false;
    assert(hv_instance_disable(&a) == 0 && !first.allocated);
    unsigned releases = first.releases;
    assert(hv_instance_disable(&a) == 0 && first.releases == releases);
    assert(hv_instance_enable(&a) == 0);
    int64_t next = create(&a, 7);
    assert(next > old);
    assert(hv_instance_call(&a, 7, SYLE_GUEST_START, old, 0) == -SYLE_GUEST_ENOENT);
    assert(hv_instance_release(&a) == 0);
    assert(hv_instance_init(&a, 9, &backend, &first));
    assert(hv_instance_enable(&a) == 0 && create(&a, 9) > next);
    assert(hv_instance_release(&a) == 0);

    assert(hv_instance_init(&a, 9, &backend, &first));
    assert(hv_instance_enable(&a) == 0);
    first.fail_prepare = true;
    first.fail_stop = true;
    assert(create(&a, 9) == -SYLE_GUEST_EQUARANTINED && first.allocated);
    assert(hv_instance_release(&a) == -SYLE_GUEST_EQUARANTINED);
    first.fail_stop = false;
    assert(hv_instance_release(&a) == 0 && !first.allocated);
    a.vm.generation = INT64_MAX;
    assert(hv_instance_init(&a, 9, &backend, &first));
    assert(hv_instance_enable(&a) == 0);
    assert(create(&a, 9) == -SYLE_GUEST_EEXHAUSTED);
    assert(hv_instance_release(&a) == 0);
    assert(hv_instance_release(&b) == 0 && !second.allocated);
    /* Management requests can precede backend registration. */
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_ENOTSUP);
    assert(hv_management_bind(&backend, &first));
    assert(hv_management_call(SYLE_GUEST_REAP, 0, 0) == 0);
    assert(hv_disable() == 0 && hv_enable() == 0);
    assert(hv_management_exit() == 0);
    assert(!hv_management_bind(&backend, &first));
    puts("HV instance: independent host resources, ordered teardown, acquisition/VM/host failure retention, isolation, generations and reentry PASS");
}
