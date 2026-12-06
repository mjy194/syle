#pragma once
#include "../../hvpp/vm/uefi_round_driver.h"

static bool stage_yes(void *ctx) { (void)ctx; return true; }
static enum vm_round_outcome stage_pass(void *ctx) { (void)ctx; return VM_ROUND_CONTINUE; }
static void stage_plan(void *ctx, struct syle_uefi_peer_plan *p) { (void)ctx; (void)p; }
static enum syle_uefi_primary_route stage_route(void *ctx) { (void)ctx; return SYLE_UEFI_PRIMARY_NATIVE; }
static enum vm_round_outcome stage_enter(void *ctx, uint64_t budget, uint64_t *used) {
    (void)ctx; (void)budget; (void)used;
    return VM_ROUND_CONTINUE;
}
static void stage_completion(void *ctx, struct syle_uefi_peer_completion *p) { (void)ctx; (void)p; }
static bool stage_burst(void *ctx, struct syle_vm_handle *h, struct vm_burst_ops *o, uint64_t **n) {
    (void)ctx; (void)h; (void)o; (void)n;
    return false;
}
static bool stage_dispatch(void *ctx, uint64_t reason) { (void)ctx; (void)reason; return true; }
static void stage_fail(void *ctx, unsigned line) { assert(ctx && line); }

static struct syle_uefi_round_io stage_fixture(struct firmware_vm *vm) {
    static uint64_t observed;
    static uint32_t resume;
    return (struct syle_uefi_round_io){
        vm, &vm->smp, &resume, &observed, stage_yes, stage_yes, stage_pass, stage_plan, stage_route,
        stage_yes, stage_yes, stage_enter, stage_burst, stage_completion,
        stage_dispatch, stage_pass, stage_fail,
    };
}
