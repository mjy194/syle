#include "../../hvpp/boot/uefi_machine.h"
#include <assert.h>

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
