#include "../core/firmware_vm.h"
#include "../core/instance.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vm firmware_vm;
static unsigned disk_bytes = 1, prepares, releases, acquires, closes;
static int host_pool;
static int acquire_cpus(void *ctx){assert(ctx==&host_pool);acquires++;return 0;}
static int release_cpus(void *ctx){assert(ctx==&host_pool);closes++;return 0;}
static const struct hv_instance_resources fmg_resources={acquire_cpus,release_cpus};
static int prepare(void *context, uint64_t profile) {
    assert(context == &firmware_vm && profile == 1);
    assert(firmware_vm.control.installed && firmware_vm.selected_ap == 1);
#ifdef SYLE_M2_NESTED
    assert(firmware_vm.nested_current == firmware_vm.nested);
#endif
    prepares++;
    return 0;
}
static int idle(void *context) { assert(context == &firmware_vm); return 0; }
static int release(void *context) { assert(context == &firmware_vm); releases++; return 0; }
static const struct guest_backend fmg_ops = {
    .prepare = prepare, .start = idle, .stop = idle, .release = release
};
static void log_text(const char *text) { (void)text; }
#include "install.inc"
int main(void) {
    assert(firmware_managed_install());
    assert(!prepares && !releases && !acquires && !closes);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(!firmware_managed_install());
    assert(hv_enable() == 0 && hv_enable() == 0 && acquires == 1);
    int64_t handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 1);
    assert(hv_management_call(SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(releases == 1 && acquires == 1 && closes == 0);
    handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 2 && acquires == 1 && closes == 0);
    assert(hv_disable() == 0 && releases == 2 && closes == 1);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(hv_enable() == 0);
    int64_t next = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(next > handle && prepares == 3);
    assert(hv_management_exit() == 0 && releases == 3 && acquires == 2 && closes == 2);
    assert(!firmware_managed_install());
    assert(hv_enable() == -SYLE_GUEST_ENOTSUP);
    puts("firmware registration: disabled admission, explicit enable, drain/re-enable and final exit PASS");
}
