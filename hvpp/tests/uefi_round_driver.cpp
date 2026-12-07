#include "../vm/uefi_round_driver.h"
#include <cassert>
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../../hv/core/firmware_ap.h"
}

namespace {
    struct fixture {
        firmware_vm vm{};
        firmware_ap_cpu aps[SYLE_GUEST_MAX_VCPUS - 1]{};
        unsigned probed{}, stepped{}, dispatches{}, failures{}, completed{}, count{};
        bool defer{}, parallel{}, fail_dispatch{};
        bool parked{}, nested{};
    } s;
    void check(firmware_vm *vm) { assert(vm == &s.vm); }
}

extern "C" {
bool syle_round_begin(firmware_vm *vm) { check(vm); return true; }
bool syle_round_service_devices(firmware_vm *vm) { check(vm); return true; }
syle_uefi_round_caps syle_round_capabilities(const firmware_vm *vm) {
    assert(vm == &s.vm);
    return {.count = s.count, .host_cpus = s.defer && !s.parallel ? 128u : 4u, .rotate = true, .runtime_parallel = s.parallel,
            .fixed_parallel = s.defer && !s.parallel, .group_deferred = false, .nested_first = s.parallel,
            .nested_second = false, .nested_last = false, .runtime_smp = s.parked,
            .nested_suspended = s.nested, .immediate_power = false, .poweroff = false, .io_failed = false, .native_irq_policy = false};
}
bool syle_round_peer_backoff(firmware_vm *vm, unsigned) { check(vm); return false; }
syle_uefi_peer_state syle_round_peer_state(const firmware_vm *vm, unsigned) { assert(vm == &s.vm); return {}; }
bool syle_vm_poll_lapic(unsigned) { assert(false); return false; }
void syle_round_peer_pmu(firmware_ap_cpu *) { assert(false); }
bool guest_apic_select(const guest_apic *, uint8_t *) { assert(false); return false; }
bool syle_round_step_peer(firmware_vm *vm) { check(vm); ++s.stepped; return true; }
bool syle_round_run_runtime_group(firmware_vm *vm) { check(vm); ++s.completed; return true; }
bool syle_round_run_fixed_group(firmware_vm *, uint64_t, uint64_t) { assert(false); return false; }
void firmware_bsp_branch(const char *name) { assert(name); }
bool syle_round_prepare_nested(firmware_vm *vm, bool *idle) { check(vm); *idle = true; return true; }
void syle_round_note_nested_entry(firmware_vm *) { assert(false); }
vm_round_outcome syle_round_enter_native(firmware_vm *vm, uint64_t, uint64_t *used) {
    check(vm); assert(*used == 1);
    vm->smp.cycle_exit_pending = true;
    vm->smp.cycle_exit_reason = 42;
    return VM_ROUND_CONTINUE;
}
uint32_t syle_hv_selected_lane() { return 0; }
bool syle_hv_read_lane(uint32_t, uint32_t, uint64_t *) { assert(false); return false; }
bool syle_ap_clock_read_exit(uint64_t, void *, bool (*)(void *, uint32_t, uint64_t *)) { return false; }
bool syle_round_clock_enter(firmware_vm *) { return false; }
bool syle_bsp_dispatch_receipt(firmware_vm *, uint64_t) { return false; }
bool syle_vm_ctx_burst(syle_vm_handle, const vm_burst_ops *, uint32_t, uint64_t *, uint64_t *) { assert(false); return false; }
bool syle_round_dispatch_primary(firmware_vm *vm, uint64_t reason) {
    check(vm); assert(reason == 42);
    ++s.dispatches;
    return !s.fail_dispatch;
}
void syle_round_after_exit_diagnostics(firmware_vm *vm) { check(vm); }
bool syle_round_platform_poweroff(firmware_vm *) { assert(false); return false; }
void syle_round_failure(firmware_vm *vm, unsigned line) { check(vm); assert(line); ++s.failures; }
}

int main() {
    s.vm.aps = s.aps;
    for (auto &ap : s.aps)
        ap.runnable = true;
    s.vm.smp.handoff = true;
    s.vm.bsp.legacy_pic.active = true;
    vm_run_ops ops{};
    assert(syle_uefi_round_bind(&s.vm, &ops) && ops.begin(ops.context));
    uint64_t used = 0;
    const auto stage = [&](unsigned i) { return ops.stages[i](ops.context, 64, &used); };
    s.count = 16;
    assert(stage(0) == VM_ROUND_CONTINUE && used == 1);
    assert(stage(1) == VM_ROUND_CONTINUE && s.stepped == 8 && s.vm.smp.ap_cursor == 8 && s.vm.selected_ap == 1);
    s.defer = true;
    s.count = 128;
    assert(stage(1) == VM_ROUND_CONTINUE && static_cast<uint64_t>(s.vm.smp.cycle_parallel_aps) == UINT64_MAX - 1 && static_cast<uint64_t>(s.vm.smp.cycle_parallel_aps >> 64) == UINT64_MAX);
    s.parallel = true;
    s.count = 6;
    assert(stage(1) == VM_ROUND_CONTINUE && s.vm.smp.cycle_schedule_peers && s.vm.smp.nested_bsp_turn == 1);
    assert(stage(1) == VM_ROUND_CONTINUE && !s.vm.smp.cycle_schedule_peers && s.vm.smp.nested_bsp_turn == 2);
    assert(stage(4) == VM_ROUND_CONTINUE && s.completed == 0);
    assert(stage(5) == VM_ROUND_CONTINUE && s.dispatches == 0);
    s.defer = s.parallel = false;
    s.parked = s.vm.bsp_halted = true;
    assert(stage(2) == VM_ROUND_YIELD && !s.vm.smp.cycle_exit_pending);
    s.parked = s.vm.bsp_halted = false;
    s.nested = true;
    assert(stage(2) == VM_ROUND_CONTINUE && !s.vm.smp.cycle_exit_pending);
    s.nested = false;
    s.parallel = true;
    assert(stage(2) == VM_ROUND_CONTINUE && s.vm.smp.cycle_exit_pending);
    s.vm.smp.cycle_schedule_peers = s.vm.smp.cycle_run_peers_after_receipt = true;
    assert(stage(4) == VM_ROUND_CONTINUE && s.completed == 1);
    s.fail_dispatch = true;
    assert(stage(5) == VM_ROUND_FAILED && s.failures == 1 && s.vm.smp.cycle_exit_pending && !s.vm.bsp.native.resume && !s.vm.observed_exits);
    s.fail_dispatch = false;
    assert(stage(5) == VM_ROUND_CONTINUE && !s.vm.smp.cycle_exit_pending && s.dispatches == 2 && s.vm.bsp.native.resume == 1 && s.vm.observed_exits == 1);
    s.vm.smp = {};
    assert(s.vm.observed_exits == 1);
}
