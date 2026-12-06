#include "../../hvpp/vm/bsp_runtime.hpp"
#include "../../hvpp/vm/firmware_burst.h"
#include "../../hvpp/support/diag.hpp"

extern "C" {
#include "../core/firmware_smp.h"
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
unsigned calls, enters, groups, failures, commits, acknowledgments, burst_calls;
bool report_exit, broken_receipt, fail_commit, nested;

syle_bsp_entry reset() {
    cpu = {};
    smp = {};
    consumed = observed = diagnostic_reason = 0;
    calls = enters = groups = failures = commits = acknowledgments = burst_calls = 0;
    report_exit = true;
    broken_receipt = fail_commit = nested = false;
    return {.handle = {&cpu, 1}, .platform = nullptr, .cpu = &cpu, .smp = &smp, .vmcs = 12,
            .remaining = 4, .consumed = &consumed, .observed = &observed, .diagnostic_reason = &diagnostic_reason,
            .irq_attempt = 0, .window_attempt = 0, .halt_entry_event = 0, .peer_mask = 0, .lapic_vector = 0,
            .schedule = SYLE_BSP_SOLO, .parallel_l1 = false, .schedule_peers = false, .force_serial = false,
            .classify_nested_register = false, .native_irq = nullptr, .disk = false, .native_paging = false,
            .smp_enabled = false, .halt_enabled = false, .pic_connected = false, .staged = false, .windowed = false,
            .halt_receipt = false, .entered_halted = false};
}

void snapshot() {
    cpu.native.entry_status = 1;
    cpu.exit.reason = 17;
    cpu.exit.vmcs = broken_receipt ? 13 : 12;
    cpu.exit.valid = CPU_EXIT_BASIC | CPU_EXIT_EVENTS;
}
}

bool syle_vm_ctx_entry(syle_vm_handle handle, const vm_entry_ops *ops) {
    assert(handle.owner == &cpu && handle.generation == 1 && calls++ == 0 && !smp.cycle_exit_pending);
    const bool executed = ops->execute(ops->context);
    assert(!smp.cycle_exit_pending);
    return executed && ops->settle(ops->context);
}
extern "C" bool firmware_bsp_failure(firmware_vm *, unsigned) {
    assert(!smp.cycle_exit_pending);
    ++failures;
    return false;
}
extern "C" bool firmware_bsp_safe() { return true; }
extern "C" void firmware_bsp_fatal() { assert(false); }
extern "C" bool firmware_bsp_read(uint32_t field, uint64_t *) { assert(field == 0x4400); return false; }
extern "C" bool firmware_bsp_irq_identity() { return true; }
extern "C" bool firmware_bsp_irq_write(void *, uint32_t, uint64_t) { assert(false); return false; }
extern "C" bool firmware_bsp_pic_write(void *, uint32_t, uint64_t) { assert(false); return false; }
extern "C" bool firmware_bsp_group(syle_bsp_schedule mode, __uint128_t peers, lvs_result *result) {
    assert(mode != SYLE_BSP_SOLO && (mode != SYLE_BSP_FIXED_GROUP || peers == 2) && *result == LVS_BAD_STATE);
    ++groups;
    snapshot();
    if (report_exit)
        *result = LVS_EXIT;
    return true;
}
extern "C" lvs_result firmware_bsp_enter(lvs_state *state, const lvs_ops *ops) {
    assert(state == &cpu.state && ops == &cpu.state_ops && !smp.cycle_exit_pending);
    ++enters;
    snapshot();
    return LVS_EXIT;
}
extern "C" bool firmware_bsp_nested_register(uint64_t) { return false; }
extern "C" bool firmware_bsp_nested_ready(const firmware_vm *) { return nested; }
extern "C" bool firmware_bsp_dispatch(uint64_t reason) { return reason == 17; }
extern "C" bool firmware_bsp_exception_pending(const firmware_vm *) { return false; }
extern "C" bool firmware_bsp_exception_after(firmware_vm *, bool, uint32_t, uint32_t, uint32_t) { assert(false); return false; }
extern "C" bool firmware_bsp_sync_paging(cpu_control_state *) { assert(false); return false; }
extern "C" void firmware_bsp_irq_accepted(unsigned vector) {
    assert(vector == 64 && commits == 1 && !smp.cycle_exit_pending);
    ++acknowledgments;
}
extern "C" void firmware_bsp_tpr_readback() { assert(acknowledgments == 1 && !smp.cycle_exit_pending); }
extern "C" bool firmware_bsp_lapic_accepted(unsigned) { assert(false); return false; }
extern "C" bool firmware_bsp_pic_after(firmware_vm *, bool, uint32_t, uint32_t, bool *) { assert(false); return false; }
extern "C" bool firmware_bsp_halt_after(bool, bool, bool) { assert(false); return false; }
extern "C" void firmware_bsp_wake(uint64_t) { assert(false); }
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
extern "C" enum fiw_result fiw_after(fiw_state *, uint64_t, uint64_t, uint64_t, uint32_t, uint32_t, bool, void *, lei_write) {
    assert(false); return FIW_RECHECK;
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
namespace syle::diag {
void text(const char *) noexcept {}
void hex(uint64_t) noexcept {}
void direct() noexcept {}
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
    std::puts("BSP runtime: guarded phases, entry result proof, peer deferral, LAPIC receipt, nested burst PASS");
}
