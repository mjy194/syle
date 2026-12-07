#include "../../hvpp/vm/bsp_runtime.hpp"
#include "../../hvpp/vm/firmware_burst.h"
#include "../../hvpp/support/diag.hpp"

extern "C" {
#include "../core/firmware_vm.h"
#include "../core/firmware_smp.h"
#include "../firmware_irq_apic.h"
#include "../../hvpp/support/diag_abi.h"
#include "../core/firmware_vcpu.h"
#include "../firmware_timer_irq_delivery.h"
}

#include <cassert>
#include <cstdio>
#include <initializer_list>

namespace {
firmware_vcpu_execution cpu{};
firmware_smp_state smp{};
uint64_t consumed, observed, diagnostic_reason;
unsigned calls, enters, groups, failures, commits, acknowledgments, burst_calls, exception_settles;
bool report_exit, broken_receipt, fail_commit, nested;
firmware_vm round_vm{};
uint64_t primary_caps;
unsigned timer_writes, tsc_prepares, clock_syncs, disk_ticks;
bool native_prepare, fail_clock_sync;
firmware_vm *clock_sync_vm, *disk_tick_vm;

firmware_vcpu_execution &active_cpu() { return native_prepare ? round_vm.bsp : cpu; }
firmware_smp_state &active_smp() { return native_prepare ? round_vm.smp : smp; }

syle_bsp_entry reset() {
    cpu = {};
    smp = {};
    consumed = observed = diagnostic_reason = 0;
    calls = enters = groups = failures = commits = acknowledgments = burst_calls = exception_settles = 0;
    report_exit = true;
    broken_receipt = fail_commit = nested = false;
    return {.handle = {&cpu, 1}, .platform = nullptr, .cpu = &cpu, .smp = &smp, .vmcs = 12,
            .remaining = 4, .consumed = &consumed, .observed = &observed, .diagnostic_reason = &diagnostic_reason,
            .irq_attempt = 0, .window_attempt = 0, .halt_entry_event = 0, .peer_mask = 0, .lapic_vector = 0,
            .schedule = SYLE_BSP_SOLO, .parallel_l1 = false, .schedule_peers = false, .force_serial = false,
            .classify_nested_register = false, .native_irq = nullptr, .disk = false, .native_paging = false,
            .smp_enabled = false, .halt_enabled = false, .observe_halt = false, .debug_pf = false, .pic_connected = false, .staged = false, .windowed = false,
            .halt_receipt = false, .entered_halted = false};
}

void snapshot() {
    auto &cpu = active_cpu();
    cpu.native.entry_status = 1;
    cpu.exit.reason = 17;
    cpu.exit.vmcs = broken_receipt ? 13 : 12;
    cpu.exit.valid = CPU_EXIT_BASIC | CPU_EXIT_EVENTS;
}
}

bool syle_vm_ctx_entry(syle_vm_handle handle, const vm_entry_ops *ops) {
    assert(handle.owner == &active_cpu() && handle.generation == 1 && calls++ == 0 && !active_smp().cycle_exit_pending);
    const bool executed = ops->execute(ops->context);
    assert(!active_smp().cycle_exit_pending);
    return executed && ops->settle(ops->context);
}
extern "C" void syle_round_failure(firmware_vm *, unsigned) {
    assert(!active_smp().cycle_exit_pending);
    ++failures;
}
extern "C" bool syle_vm_host_safe() { return true; }
extern "C" void syle_vm_host_fatal() { assert(false); }
extern "C" uint32_t syle_hv_selected_lane() { return 0; }
extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *value) {
    assert(lane == 0);
    if (!native_prepare) {
        assert(field == 0x4400);
        return false;
    }
    assert(field == 0x6820 || field == 0x4016 || field == 0x4018 || field == 0x401a);
    *value = field == 0x6820 ? 0x202 : 0;
    return true;
}
extern "C" bool syle_vm_irq_identity() { return true; }
extern "C" bool firmware_bsp_group(syle_bsp_schedule mode, __uint128_t peers, lvs_result *result) {
    assert(mode != SYLE_BSP_SOLO && (mode != SYLE_BSP_FIXED_GROUP || peers == 2) && *result == LVS_BAD_STATE);
    ++groups;
    snapshot();
    if (report_exit)
        *result = LVS_EXIT;
    return true;
}
extern "C" lvs_result firmware_bsp_enter(lvs_state *state, const lvs_ops *ops) {
    assert(state == &active_cpu().state && ops == &active_cpu().state_ops && !active_smp().cycle_exit_pending);
    ++enters;
    snapshot();
    return LVS_EXIT;
}
extern "C" bool syle_ap_nested_register_exit(uint64_t, void *, bool (*)(void *, uint32_t, uint64_t *)) { return false; }
extern "C" bool firmware_bsp_nested_ready(const firmware_vm *) { return nested; }
extern "C" bool syle_bsp_dispatch_receipt(firmware_vm *, uint64_t reason) { return reason == 17; }
extern "C" bool syle_exception_pending(const vcpu_gp_event *gp, const vcpu_debug_pf *debug_pf) {
    return (debug_pf && debug_pf->pending) || (gp && gp->pending);
}
extern "C" bool firmware_bsp_exception_after(firmware_vm *, bool, uint32_t, uint32_t, uint32_t) {
    ++exception_settles;
    return true;
}
extern "C" bool syle_vm_sync_paging(cpu_control_state *) { assert(false); return false; }
extern "C" void firmware_bsp_irq_accepted(unsigned vector) {
    assert(vector == 64 && commits == 1 && !smp.cycle_exit_pending);
    ++acknowledgments;
}
extern "C" void firmware_bsp_tpr_readback() { assert(acknowledgments == 1 && !smp.cycle_exit_pending); }
extern "C" bool syle_vm_lapic_accepted(unsigned, unsigned) { assert(false); return false; }
extern "C" bool firmware_bsp_pic_after(firmware_vm *, bool, uint32_t, uint32_t, bool *) { assert(false); return false; }
extern "C" bool syle_halt_after_entry(fhl_state *, bool, bool, bool, const struct syle_halt_io *) { assert(false); return false; }
extern "C" void syle_diag_irq(syle_diag_irq_kind, const char *, unsigned, unsigned, uint64_t, unsigned) { assert(false); }
bool cpu_local_events_valid(const vcpu_gp_event *, const vcpu_debug_pf *, const struct vcpu_event_commit *) { return true; }
bool vcpu_event_commit(struct vcpu_event_commit *, guest_apic *, unsigned vector, bool proven, uint64_t reason,
                       uint64_t, void *, bool (*)(void *, uint32_t, uint64_t)) {
    assert(vector == 64 && proven && reason == 17 && !smp.cycle_exit_pending);
    ++commits;
    return !fail_commit;
}
extern "C" enum ftis_result ftid_after(ftis_session *, const fine_outcome *, void *, lei_write) {
    assert(false); return FTIS_ACCOUNTED;
}
bool syle_nested_burst_eligible(lvs_result result, uint32_t status, uint64_t, uint64_t, uint64_t *reason,
    bool (*)(uint32_t, uint64_t *), bool (*)(uint64_t)) {
    assert(result == LVS_EXIT && status == 1);
    *reason = 17;
    return true;
}
bool syle_nested_burst_enter(firmware_vcpu_execution *bank, lvs_result *result, const syle_burst_entry_ops *ops) {
    assert(bank == &cpu);
    *result = ops->enter(&bank->state, &bank->state_ops);
    return true;
}
bool syle_vm_ctx_burst(syle_vm_handle, const vm_burst_ops *ops, uint32_t limit, uint64_t *obs, uint64_t *used) {
    assert(limit == 16 && obs == &observed && used == &consumed && !smp.cycle_exit_pending);
    ++burst_calls;
    return ops->eligible(ops->context) && ops->dispatch(ops->context) && ops->enter(ops->context);
}
extern "C" {
syle_bsp_prepare_caps firmware_bsp_prepare_caps() {
    syle_bsp_prepare_caps caps{};
    caps.vmcs = 12;
    caps.reason = &diagnostic_reason;
    caps.primary = primary_caps;
    caps.cpu_count = 4;
    // This is still the firmware IRQ path even in a Windows profile.
    caps.disk = caps.smp = caps.native_profile = true;
    return caps;
}
bool syle_vm_clock_sync_vm(firmware_vm *vm) {
    ++clock_syncs;
    clock_sync_vm = vm;
    return !fail_clock_sync;
}
bool firmware_bsp_tick_disk(firmware_vm *vm) {
    ++disk_ticks;
    disk_tick_vm = vm;
    return true;
}
bool firmware_bsp_debug_admit(firmware_vcpu_execution *) { return true; }
bool firmware_bsp_pic_ready(firmware_vm *, uint64_t) { return true; }
bool firmware_bsp_lint_quiet(const firmware_vm *) { assert(false); return false; }
uint64_t syle_exception_info(const vcpu_debug_pf *debug_pf) {
    return debug_pf && debug_pf->pending ? UINT64_C(0x80000b0e) : UINT64_C(0x80000b0d);
}
bool firmware_bsp_input(firmware_vm *) { assert(false); return false; }
bool firmware_bsp_exception_prepare(firmware_vm *) { assert(false); return false; }
bool firmware_bsp_native_irq_prepare(unsigned *) { assert(false); return false; }
bool syle_vm_lapic_before(unsigned, unsigned *) { assert(false); return false; }
bool firmware_bsp_pic_prepare(firmware_vm *, bool *) { assert(false); return false; }
bool syle_vcpu_irq_snapshot(bool, bool, lei_snapshot *snapshot, uint32_t *primary) {
    *snapshot = {};
    snapshot->rflags = 0x202;
    *primary = 0;
    return true;
}
bool firmware_bsp_tsc_prepare(firmware_vm *) { ++tsc_prepares; return true; }
bool syle_halt_entry_check(const fhl_state *, void *, bool (*)(void *, uint32_t, uint64_t *)) { assert(false); return false; }
bool firmware_bsp_idle_pic(firmware_vm *) { assert(false); return false; }
bool firmware_bsp_console_poll() { assert(false); return false; }
void firmware_bsp_branch(const char *) {}
void syle_diag_set_quiet(bool) {}
void syle_diag_finish() {}
void syle_diag_text(const char *) {}
void syle_diag_hex(uint64_t) {}
bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    assert(lane == 0 && field == 0x482e && value && native_prepare);
    ++timer_writes;
    return true;
}
bool syle_bsp_native_commit_failed() { assert(false); return false; }
bool fag_valid(const fag_state *) { return true; }
bool fiap_select(const fag_state *, const ftis_session *, bool *ready) { *ready = false; return true; }
enum ftis_result ftis_before(ftis_session *, uint64_t, uint64_t, const lei_snapshot *, void *, lei_write, uint64_t *) {
    assert(false); // No vector is pending during the first window initialization.
    return FTIS_ACCOUNTED;
}
}

static void test_primary_capability_word(uint64_t capability_msr, bool admitted) {
    reset();
    round_vm = {};
    native_prepare = true;
    primary_caps = capability_msr;
    timer_writes = tsc_prepares = clock_syncs = disk_ticks = 0;
    fail_clock_sync = false;
    clock_sync_vm = disk_tick_vm = nullptr;
    round_vm.vm_handle = {&round_vm.bsp, 1};
    round_vm.bsp.irq_session.ready = true;
    uint64_t used = 1;

    const auto result = syle_round_enter_native(&round_vm, 4, &used);
    assert(result == (admitted ? VM_ROUND_CONTINUE : VM_ROUND_FAILED));
    assert(round_vm.bsp.irq_window.ready == admitted && round_vm.smp.cycle_exit_pending == admitted);
    assert(tsc_prepares == unsigned(admitted) && timer_writes == unsigned(admitted) && enters == unsigned(admitted));
    assert(failures == unsigned(!admitted));
    assert(clock_syncs == 1 && disk_ticks == 1 && clock_sync_vm == &round_vm && disk_tick_vm == &round_vm);
    native_prepare = false;
}

namespace syle::diag {
void text(const char *) noexcept {}
void hex(uint64_t) noexcept {}
void direct() noexcept {}
bool ok() noexcept { return true; }
}

int main() {
    auto in = reset();
    assert(syle_bsp_execute_entry(&in) && enters == 1 && smp.cycle_exit_pending && smp.cycle_exit_reason == 17);
    in = reset();
    in.schedule = SYLE_BSP_FIXED_GROUP;
    in.schedule_peers = true;
    in.peer_mask = 2;
    assert(syle_bsp_execute_entry(&in) && groups == 1 && enters == 0 && smp.cycle_parallel_aps == 2);
    in = reset();
    in.schedule = SYLE_BSP_RUNTIME_GROUP;
    in.parallel_l1 = in.schedule_peers = true;
    report_exit = false;
    assert(!syle_bsp_execute_entry(&in) && groups == 1 && enters == 0 && failures == 1 && !smp.cycle_exit_pending);
    in = reset();
    broken_receipt = true;
    assert(!syle_bsp_execute_entry(&in) && failures == 1 && !smp.cycle_exit_pending);
    for (const bool reject : {false, true}) {
        in = reset();
        in.schedule = SYLE_BSP_RUNTIME_GROUP;
        in.parallel_l1 = in.schedule_peers = in.disk = true;
        const bool native_irq = true;
        in.native_irq = &native_irq;
        in.lapic_vector = 64;
        fail_commit = reject;
        assert(syle_bsp_execute_entry(&in) == !reject);
        assert(enters == 1 && !groups && commits == 1 && acknowledgments == unsigned(!reject));
        assert(smp.cycle_exit_pending == !reject && smp.cycle_run_peers_after_receipt == !reject);
    }
    in = reset();
    nested = cpu.legacy_pic.active = true;
    assert(syle_bsp_execute_entry(&in) && enters == 2 && burst_calls == 1 && smp.cycle_exit_pending);
    for (const bool debug_pf_enabled : {false, true}) {
        in = reset();
        in.disk = true;
        in.debug_pf = debug_pf_enabled;
        cpu.debug_pf.pending = true;
        assert(syle_bsp_execute_entry(&in) && enters == 1 && exception_settles == unsigned(debug_pf_enabled));
    }
    // Interrupt-window exiting is allowed by the upper half of the VMX MSR.
    constexpr uint64_t window_allowed = UINT64_C(4) << 32;
    test_primary_capability_word(window_allowed, true);
    test_primary_capability_word(0, false);
    test_primary_capability_word(window_allowed | 4, false); // Always-on is not switchable.
    {
        reset();
        round_vm = {};
        native_prepare = true;
        fail_clock_sync = true;
        clock_syncs = disk_ticks = 0;
        clock_sync_vm = disk_tick_vm = nullptr;
        round_vm.vm_handle = {&round_vm.bsp, 1};
        uint64_t used = 1;
        assert(syle_round_enter_native(&round_vm, 4, &used) == VM_ROUND_FAILED);
        assert(clock_syncs == 1 && clock_sync_vm == &round_vm && disk_ticks == 0 && disk_tick_vm == nullptr);
        fail_clock_sync = false;
        native_prepare = false;
    }
    std::puts("BSP prepare: 64-bit VMX primary capability, first IRQ-window initialization and fail-closed rejection PASS");
    std::puts("BSP runtime: guarded phases, entry result proof, peer deferral, LAPIC receipt, nested burst PASS");
}
