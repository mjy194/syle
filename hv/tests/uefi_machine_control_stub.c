#include "../uefi_control_abi.h"
#include <assert.h>
#include "../../hvpp/mach/firmware_start.h"

static void *ctx;
static bool (*quiesce_hook)(void *);
static bool (*flush_hook)(void *);
static bool (*release_hook)(void *);

bool syle_uefi_machine_configure(const struct syle_uefi_machine_config *cfg, void *user,
                                 bool (*q)(void *), bool (*f)(void *), bool (*r)(void *)) {
    assert(cfg && cfg->vcpu_count && user && q && f && r);
    ctx = user;
    quiesce_hook = q;
    flush_hook = f;
    release_hook = r;
    return true;
}
bool syle_uefi_machine_is_configured(void) { return ctx != 0; }
bool syle_uefi_machine_is_faulted(void) { return false; }
bool syle_uefi_machine_quiesce(void) { return !ctx || quiesce_hook(ctx); }
bool syle_uefi_machine_flush_storage(void) { return !ctx || flush_hook(ctx); }
bool syle_uefi_machine_reap(void) {
    if (ctx && !release_hook(ctx))
        return false;
    ctx = 0;
    return true;
}

/* The registration fixture has no backing devices or platform finalization. */
bool syle_firmware_quiesce(struct firmware_vm *vm, void (*drop)(bool),
                           bool (*display)(struct firmware_memory *,const struct frfb_state *,uint64_t,bool)) {
    return vm && !drop && !display;
}
bool syle_firmware_flush(struct firmware_vm *vm) { return vm != 0; }
bool syle_firmware_unbind_devices(struct firmware_vm *vm) { return vm != 0; }
