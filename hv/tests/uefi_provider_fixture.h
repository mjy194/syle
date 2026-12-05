#pragma once
#include "../../hvpp/boot/uefi_machine_control.h"

static int fake_prepare(void *, uint64_t);
static int fake_start(void *);
static int fake_stop(void *);
static int fake_release(void *);

static bool pending;
static bool begin(void *ctx) { return ctx == &firmware_vm; }
static void clear_pending(void *ctx) { assert(ctx == &firmware_vm); pending = false; }
static bool succeeds(void *ctx) { assert(ctx == &firmware_vm); return true; }
static bool ready(void *ctx) { assert(ctx == &firmware_vm); return disk_bytes != 0; }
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
static void profile(void *ctx, struct syle_uefi_control_profile *out) {
    assert(ctx == &firmware_vm);
    out->lane_count = 1;
    out->machine.vcpu_count = 1;
}
static enum vm_round_outcome before_entry(void *ctx) {
    assert(ctx == &firmware_vm);
    return VM_ROUND_CONTINUE;
}
static void peer_plan(void *ctx, struct syle_uefi_peer_plan *out) { assert(ctx == &firmware_vm); (void)out; }
static enum syle_uefi_primary_route primary_route(void *ctx) { assert(ctx == &firmware_vm); return SYLE_UEFI_PRIMARY_NATIVE; }
static enum vm_round_outcome run_primary(void *ctx, uint64_t remaining, uint64_t *used) {
    assert(ctx == &firmware_vm && remaining && *used == 1);
    pending = true;
    return VM_ROUND_CONTINUE;
}
static bool clock_burst(void *ctx, struct syle_vm_handle *vm, struct vm_burst_ops *ops, uint64_t **count) {
    assert(ctx == &firmware_vm);
    (void)vm; (void)ops; (void)count;
    return false;
}
static bool has_pending(void *ctx) { assert(ctx == &firmware_vm); return pending; }
static void peer_completion(void *ctx, struct syle_uefi_peer_completion *out) { assert(ctx == &firmware_vm); (void)out; }
static uint64_t exit_reason(void *ctx) { assert(ctx == &firmware_vm && pending); return 12; }
static bool dispatch_exit(void *ctx, uint64_t reason) { assert(ctx == &firmware_vm && pending && reason == 12); return true; }
static void retire_exit(void *ctx) { assert(ctx == &firmware_vm && pending); pending = false; }
static bool snapshot(void *ctx, uint64_t *hash) { assert(ctx == &firmware_vm); *hash = 42; return true; }
static uint64_t entries(void *ctx) { assert(ctx == &firmware_vm); return 12; }
static void stopped(void *ctx) { assert(ctx == &firmware_vm); }
static void failure(void *ctx, unsigned line) { assert(ctx == &firmware_vm && line != 0); }

struct syle_uefi_control_io *syle_uefi_control_provider(void) {
    static struct syle_uefi_control_io io = {
        .round = {&firmware_vm, begin, clear_pending, succeeds, before_entry, peer_plan, primary_route, succeeds, succeeds, run_primary,
                  clock_burst, has_pending, peer_completion, dispatch_exit, exit_reason, retire_exit, before_entry, failure},
        .ctx = &firmware_vm, .state = &firmware_vm.control,
        .lane = {&host_pool, fmg_lane_read, fmg_lane_write},
        .resource_context = &host_pool,
        .ready = ready, .installed = installed, .prepare = fake_prepare, .start = fake_start,
        .release = fake_release, .stop_in_host = fake_stop, .profile = profile,
        .quiesce = succeeds, .flush = succeeds, .release_devices = succeeds, .drain = succeeds,
        .snapshot = snapshot, .entries = entries, .stopped = stopped, .failure = failure,
    };
    io.resources = fmg_resources;
    return &io;
}
