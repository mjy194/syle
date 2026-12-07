#pragma once
#include "../../hvpp/vm/uefi_round_driver.h"

bool syle_round_begin(struct firmware_vm *vm) { return vm != NULL; }
bool syle_round_service_devices(struct firmware_vm *vm) { return vm != NULL; }
bool syle_round_peer_backoff(struct firmware_vm *vm,unsigned id) { (void)vm; (void)id; return false; }
struct syle_uefi_peer_state syle_round_peer_state(const struct firmware_vm *vm,unsigned id) {
    (void)vm; (void)id; return (struct syle_uefi_peer_state){0};
}
bool syle_vm_poll_lapic(unsigned id) { (void)id; return false; }
void syle_round_peer_pmu(struct firmware_ap_cpu *ap) { (void)ap; }
bool guest_apic_select(const struct guest_apic *apic,uint8_t *v) { (void)apic; (void)v; assert(false); return false; }
void firmware_bsp_branch(const char *name) { (void)name; }
bool syle_round_prepare_nested(struct firmware_vm *vm, bool *idle) { (void)vm; (void)idle; return false; }
void syle_round_note_nested_entry(struct firmware_vm *vm) { (void)vm; }
enum vm_round_outcome syle_round_enter_native(struct firmware_vm *vm, uint64_t budget, uint64_t *used) {
    (void)vm; (void)budget; (void)used; return VM_ROUND_CONTINUE;
}
bool syle_round_dispatch_primary(struct firmware_vm *vm, uint64_t reason) { (void)vm; (void)reason; return true; }
void syle_round_after_exit_diagnostics(struct firmware_vm *vm) { (void)vm; }
bool syle_round_platform_poweroff(struct firmware_vm *vm) { (void)vm; return false; }
void syle_round_failure(struct firmware_vm *vm, unsigned line) { assert(vm && line); }

#ifndef STAGE_TEST_PEER
struct syle_uefi_round_caps syle_round_capabilities(const struct firmware_vm *vm) {
    (void)vm; return (struct syle_uefi_round_caps){0};
}
bool syle_round_step_peer(struct firmware_vm *vm) { (void)vm; return false; }
bool syle_round_run_runtime_group(struct firmware_vm *vm) { (void)vm; return false; }
bool syle_round_run_fixed_group(struct firmware_vm *vm, uint64_t low, uint64_t high) {
    (void)vm; (void)low; (void)high; return false;
}
#endif
uint32_t syle_hv_selected_lane(void) { return 0; }
bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *value) {
    (void)lane; (void)field; (void)value; assert(false); return false;
}
#ifndef STAGE_TEST_BURST
bool syle_ap_clock_read_exit(uint64_t reason, void *ctx, bool (*vmread)(void *, uint32_t, uint64_t *)) {
    (void)reason; (void)ctx; (void)vmread; return false;
}
bool syle_round_clock_enter(struct firmware_vm *vm) { (void)vm; return false; }
bool syle_bsp_dispatch_receipt(struct firmware_vm *vm, uint64_t reason) { (void)vm; (void)reason; return false; }
bool syle_vm_ctx_burst(struct syle_vm_handle h,const struct vm_burst_ops *o,uint32_t limit,uint64_t *n,uint64_t *used){
    (void)h; (void)o; (void)limit; (void)n; (void)used; assert(false); return false;
}
#endif
