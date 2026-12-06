#pragma once
#include "../uefi_control_abi.h"
#include "../mach_profile.h"
#include "../../hvpp/mach/firmware_machine.h"
#include "../../hvpp/vm/uefi_round_driver.h"

static int fake_prepare(void *, uint64_t);
static int fake_start(void *);
static int fake_stop(void *);
static int fake_release(void *);

static uint64_t observed;
static const struct sg_memory_ops fixture_memory;
static void fixture_fatal(void) { assert(false); }
static bool begin(void *ctx) { return ctx == &firmware_vm; }
static void installed(void *ctx) {
    assert(ctx == &firmware_vm);
    firmware_vm.selected_ap = 1;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
    firmware_vm.vcpu_count = 0;
#else
    firmware_vm.vcpu_count = SYLE_GUEST_VCPU_COUNT;
#endif
#ifdef SYLE_NESTED_VMX
    firmware_vm.nested_current = firmware_vm.nested;
#endif
}
const struct syle_mach_profile *syle_mach_active_profile(void) {
    static const struct syle_mach_profile fixture = {0};
    return &fixture;
}
/* Only verify Machine binds the VM identity and forwards the run budget.
 * Native stages and receipt processing are tested by the VM-driver suite. */
static enum vm_round_outcome fixture_step(void *ctx, uint64_t remaining, uint64_t *used) {
    assert(ctx == &firmware_vm && remaining && !*used);
    ++observed;
    *used = 1;
    return VM_ROUND_CONTINUE;
}
bool syle_uefi_round_bind(struct firmware_vm *vm, struct vm_run_ops *ops) {
    assert(vm == &firmware_vm && ops);
    *ops = (struct vm_run_ops){.context = vm, .begin = begin, .stages = {fixture_step}};
    return true;
}
static bool snapshot(void *ctx, uint64_t *hash) { assert(ctx == &firmware_vm); *hash = 42; return true; }
static void stopped(void *ctx) { assert(ctx == &firmware_vm); }
static void failure(void *ctx, unsigned line) { assert(ctx == &firmware_vm && line != 0); }

static struct syle_uefi_control_io fixture_io;
static const struct syle_machine_control fixture_machine = {.vm = &firmware_vm, .io = &fixture_io};
int syle_machine_create(const struct syle_machine_control *m, uint64_t config) {
    assert(m == &fixture_machine);
    return fake_prepare(m->vm, config);
}
int syle_machine_stop(const struct syle_machine_control *m) {
    assert(m == &fixture_machine);
    return fake_stop(m->vm);
}
int syle_machine_release(const struct syle_machine_control *m) {
    assert(m == &fixture_machine);
    return fake_release(m->vm);
}
static struct syle_uefi_control_io fixture_io = {
        .ctx = &firmware_vm, .state = &firmware_vm.control, .entry_observed = &observed,
        .memory_ops = &fixture_memory, .bsp_native = &firmware_vm.bsp.native,
        .bsp_host_dirty = &firmware_vm.bsp.state.host_dirty, .fatal = fixture_fatal,
        .disk_seed = &disk_bytes, .installed = installed, .machine = &fixture_machine, .start = fake_start,
        .snapshot = snapshot, .stopped = stopped, .failure = failure,
};
struct syle_uefi_control_io *syle_uefi_control_provider(void) {return &fixture_io;}
