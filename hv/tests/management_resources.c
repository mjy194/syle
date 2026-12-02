#include "../core/instance.h"
#include <assert.h>
#include <stdio.h>

static struct {
    bool host, vm, fail_acquire, fail_release, fail_service;
    unsigned acquires, releases, vm_releases, service_drains;
    const void *hv_identity;
} state;
static void check_reentry(void) {
    assert(hv_enable() == -SYLE_GUEST_EBUSY);
    assert(hv_disable() == -SYLE_GUEST_EBUSY);
    assert(hv_management_exit() == -SYLE_GUEST_EBUSY);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EBUSY);
}
static int acquire(void *ctx) {
    assert(ctx == &state && !state.host);
    check_reentry();
    state.acquires++;
    state.host = true;
    return state.fail_acquire;
}
static int release(void *ctx) {
    assert(ctx == &state && state.host && !state.vm);
    check_reentry();
    state.releases++;
    if (state.fail_release) return 1;
    state.host = false;
    return 0;
}
static int drain_service(void *ctx) {
    assert(ctx == &state && !state.vm);
    check_reentry();
    state.service_drains++;
    return state.fail_service;
}
static const struct hv_instance_service memory_service = {drain_service};
static int prepare(void *ctx, uint64_t profile) {
    assert(ctx == &state && state.host && !state.vm && profile == SYLE_GUEST_BOOT_PROFILE);
    const void *identity = 0;
    assert(hv_management_register_service(&memory_service, &state, &identity));
    assert(identity);
    if (state.hv_identity) assert(identity == state.hv_identity);
    state.hv_identity = identity;
    /* The callback snapshot/context cannot be replaced while registered. */
    assert(!hv_management_register_service(&memory_service, &state.acquires, &identity));
    assert(identity == state.hv_identity);
    state.vm = true;
    return 0;
}
static int start(void *ctx) { assert(ctx == &state && state.vm); return 0; }
static int stop(void *ctx) { assert(ctx == &state && state.vm); return 0; }
static int free_vm(void *ctx) {
    assert(ctx == &state && state.host && state.vm);
    state.vm = false;
    state.vm_releases++;
    return 0;
}
int main(void) {
    const struct guest_backend backend = {.prepare=prepare, .start=start, .stop=stop, .release=free_vm};
    const struct hv_instance_resources resources = {acquire, release};
    assert(hv_management_register(&backend, &state, &resources, &state));
    assert(!state.acquires && !state.host);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_ENOTSUP);
    assert(!hv_management_register(&backend, &state, &resources, &state));
    state.fail_acquire = true;
    assert(hv_enable() == -SYLE_GUEST_EQUARANTINED && state.host);
    assert(!hv_management_register(&backend, &state, &resources, &state));
    assert(hv_enable() == -SYLE_GUEST_EQUARANTINED && state.acquires == 1);
    state.fail_release = true;
    assert(hv_management_exit() == -SYLE_GUEST_EQUARANTINED && state.host);
    state.fail_release = false;
    assert(hv_disable() == 0 && !state.host && !state.vm_releases);
    state.fail_acquire = false;
    assert(hv_enable() == 0 && state.acquires == 2);
    int64_t handle = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0);
    assert(hv_management_call(SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(state.host && !state.vm);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) > handle);
    /* A retained memory service prevents physical CPU release even after VM
     * teardown has completed; later retry must not release the VM twice. */
    unsigned host_releases = state.releases;
    state.fail_service = true;
    assert(hv_disable() == -SYLE_GUEST_EQUARANTINED && !state.vm && state.host);
    assert(state.service_drains == 1 && state.releases == host_releases);
    assert(hv_enable() == -SYLE_GUEST_EQUARANTINED);
    const void *identity = state.hv_identity;
    assert(!hv_management_register_service(&memory_service, &state, &identity));
    assert(identity == state.hv_identity);
    unsigned drained_vm_releases = state.vm_releases;
    state.fail_service = false;
    state.fail_release = true;
    assert(hv_management_exit() == -SYLE_GUEST_EQUARANTINED && !state.vm && state.host);
    assert(state.service_drains == 2 && state.vm_releases == drained_vm_releases);
    unsigned vm_releases = state.vm_releases;
    state.fail_release = false;
    assert(hv_management_exit() == 0 && !state.host && state.vm_releases == vm_releases);
    assert(state.service_drains == 3);
    assert(hv_management_exit() == -SYLE_GUEST_EPERM);
    assert(!hv_management_register(&backend, &state, &resources, &state));
    assert(!hv_management_bind(&backend, &state));
    assert(!hv_management_register_service(&memory_service, &state, &identity));
    assert(identity == state.hv_identity);
    puts("HV management: partial acquisition, VM/service/CPU teardown order, stable service owner, retry and final revocation PASS");
}
