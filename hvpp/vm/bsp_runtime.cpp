#include "bsp_runtime.hpp"
#include "hv_access.h"
#include "firmware_dispatch.h"
#include "firmware_observe.h"
#include "ap_runtime.h"
#include "bsp_provider.h"
#include "exception_handler.h"
#include "firmware_burst.h"
#include "../support/diag.hpp"

extern "C" {
#include "../../hv/core/firmware_smp.h"
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/firmware_timer_irq_delivery.h"
#include "../support/diag_abi.h"

void syle_round_failure(firmware_vm *, unsigned);
bool firmware_bsp_group(syle_bsp_schedule, __uint128_t, lvs_result *);
lvs_result firmware_bsp_enter(lvs_state *, const lvs_ops *);
bool firmware_bsp_nested_ready(const firmware_vm *);
bool firmware_bsp_exception_after(firmware_vm *, bool, uint32_t, uint32_t, uint32_t);
void firmware_bsp_irq_accepted(unsigned);
void firmware_bsp_tpr_readback(void);
bool firmware_bsp_pic_after(firmware_vm *, bool, uint32_t, uint32_t, bool *);
}

namespace {
using syle::diag::text;
using syle::diag::hex;

const vcpu_debug_pf *active_debug_pf(const firmware_vcpu_execution &cpu, bool enabled) noexcept {
    return enabled ? &cpu.debug_pf : nullptr;
}

struct transaction {
    const syle_bsp_entry &in;
    lvs_result result{LVS_BAD_STATE};
    bool defer_peers{};
    uint64_t burst_reason{};
};

bool burst_eligible(void *context) {
    auto &tx = *static_cast<transaction *>(context);
    const auto &in = tx.in;
    const auto nested_register = [](uint64_t reason) {
        const auto read_ctx = [](void *, uint32_t field, uint64_t *value) {
            return syle::vm::vmcs_read(field, value);
        };
        return syle_ap_nested_register_exit(reason, nullptr, read_ctx);
    };
    return syle_nested_burst_eligible(tx.result, in.cpu->native.entry_status, *in.consumed, in.remaining,
        &tx.burst_reason, syle::vm::vmcs_read, in.classify_nested_register ? +nested_register : nullptr);
}

bool bsp_fail(firmware_vm *vm, unsigned line) {
    syle_round_failure(vm, line);
    return false;
}

bool burst_dispatch(void *context) {
    auto &tx = *static_cast<transaction *>(context);
    return syle_bsp_dispatch_receipt(tx.in.platform, tx.burst_reason);
}

bool burst_enter(void *context) {
    auto &tx = *static_cast<transaction *>(context);
    const syle_burst_entry_ops ops{
        firmware_vcpu_entry_events_valid, firmware_bsp_enter, syle_vm_host_safe, syle_vm_host_fatal, nullptr, nullptr
    };
    return syle_nested_burst_enter(tx.in.cpu, &tx.result, &ops);
}

bool execute(void *context) {
    auto &tx = *static_cast<transaction *>(context);
    const auto &in = tx.in;
    auto &cpu = *in.cpu;
    const auto *debug_pf = active_debug_pf(cpu, in.debug_pf);
    const bool receipt = in.staged || in.windowed || in.lapic_vector || cpu.legacy_pic.window ||
        syle_exception_pending(&cpu.gp, debug_pf) || in.entered_halted;
    const bool parallel = (in.schedule == SYLE_BSP_RUNTIME_GROUP && in.parallel_l1) ||
        (in.schedule == SYLE_BSP_FIXED_GROUP && in.peer_mask);
    tx.defer_peers = parallel && (receipt || in.force_serial);
    if (parallel && in.schedule_peers && !tx.defer_peers) {
        // Do not infer a BSP result from successful peer completion.
        if (!firmware_bsp_group(in.schedule, in.peer_mask, &tx.result))
            return bsp_fail(in.platform, __LINE__);
    } else {
        tx.result = firmware_bsp_enter(&cpu.state, &cpu.state_ops);
    }
    if (!syle_vm_host_safe())
        syle_vm_host_fatal();

    if (firmware_bsp_nested_ready(in.platform) && cpu.legacy_pic.active && !in.lapic_vector && !in.staged && !in.windowed &&
        !cpu.legacy_pic.window && !syle_exception_pending(&cpu.gp, debug_pf) && !in.entered_halted) {
        const vm_burst_ops ops{&tx, burst_eligible, burst_dispatch, burst_enter};
        if (!syle_vm_ctx_burst(in.handle, &ops, 16, in.observed, in.consumed))
            return bsp_fail(in.platform, __LINE__);
    }
    return true;
}

bool settle(void *context) {
    auto &tx = *static_cast<transaction *>(context);
    const auto &in = tx.in;
    auto &cpu = *in.cpu;
    const auto result = tx.result;
    bool staged = in.staged, halt_receipt = in.halt_receipt;
    uint32_t raw_reason = 0, raw_vector = 0, raw_interrupt = 0;
    bool exit_fields = false;
    if (cpu.native.entry_status == 1 && result == LVS_EXIT) {
        if (in.native_paging && cpu.native_paging && !syle_vm_sync_paging(&cpu.mode))
            return bsp_fail(in.platform, __LINE__);
        vm_exit_receipt receipt;
        exit_fields = vm_exit_receipt_read(&cpu.exit, 0, in.vmcs, &receipt);
        if (exit_fields) {
            raw_reason = receipt.reason;
            raw_vector = receipt.vectoring;
            raw_interrupt = receipt.interruption;
        }
    }
    const auto *debug_pf = active_debug_pf(cpu, in.debug_pf);
    const bool exit = cpu.native.entry_status == 1 && result == LVS_EXIT && exit_fields;
    if (in.disk && syle_exception_pending(&cpu.gp, debug_pf)) {
        if (!firmware_bsp_exception_after(in.platform, exit && syle_vm_host_safe(), raw_reason, raw_vector, raw_interrupt))
            return bsp_fail(in.platform, __LINE__);
    } else if (in.disk && in.native_irq && *in.native_irq) {
        if (in.lapic_vector) {
            if (!vcpu_event_commit(&cpu.event_commit, &cpu.lapic, in.lapic_vector,
                exit_fields && !cpu.state.host_dirty, raw_reason, raw_vector, nullptr, syle::vm::vmcs_pic_write))
                return bsp_fail(in.platform, __LINE__);
            firmware_bsp_irq_accepted(in.lapic_vector);
            staged = halt_receipt = true;
        }
        firmware_bsp_tpr_readback();
    } else if (in.disk && cpu.legacy_pic.active) {
        if (in.smp_enabled && in.lapic_vector) {
            if (!exit_fields || result != LVS_EXIT ||
                !vcpu_event_commit(&cpu.event_commit, &cpu.lapic, in.lapic_vector, !cpu.state.host_dirty,
                    raw_reason, raw_vector, nullptr, syle::vm::vmcs_pic_write) ||
                !syle_vm_lapic_accepted(0, in.lapic_vector))
                return bsp_fail(in.platform, __LINE__);
            staged = halt_receipt = true;
        } else if (in.pic_connected && !firmware_bsp_pic_after(in.platform,
            exit && syle_vm_host_safe() && syle_vm_irq_identity(), raw_reason,
            raw_vector & UINT32_C(0x80000000) ? raw_vector : 0, &halt_receipt)) {
            *in.diagnostic_reason = raw_reason;
            return bsp_fail(in.platform, __LINE__);
        }
    } else if (staged) {
        const fine_outcome evidence{.evidence = {
            .observed = {in.vmcs, in.vmcs, in.irq_attempt}, .staged_info = 0x80000020,
            .native_status = cpu.native.entry_status, .reason = raw_reason, .vectoring = raw_vector,
            .exit_interruption = raw_interrupt, .run_reported_exit = result == LVS_EXIT,
            .host_restored = !cpu.state.host_dirty && syle_vm_host_safe(), .profile_admitted = syle_vm_irq_identity()},
            .run_result = result, .status_sentinel_set = true, .exit_fields_read = exit_fields};
        const auto receipt = ftid_after(&cpu.irq_session, &evidence, nullptr, syle::vm::vmcs_irq_write);
        text("OVMF.IRQ receipt="); hex(static_cast<uint64_t>(static_cast<int64_t>(receipt)));
        text(" attempt="); hex(in.irq_attempt); text(" native_status="); hex(cpu.native.entry_status);
        text(" reason="); hex(raw_reason); text(" vectoring="); hex(raw_vector); text("\n");
        text("OVMF.IRQ receipt_owner pending="); hex(cpu.irq_session.owner.pending);
        text(" ISR="); hex(cpu.irq_session.owner.in_service); text(" reserved="); hex(cpu.irq_session.owner.reserved);
        text(" terminal="); hex(cpu.irq_session.owner.terminal); text("\n");
        if (receipt != FTIS_ACCOUNTED)
            return bsp_fail(in.platform, __LINE__);
        if (in.halt_enabled)
            halt_receipt = true;
    }
    if (in.windowed) {
        uint64_t actual_primary;
        if (!exit_fields || !syle_vm_irq_identity() || !syle::vm::vmcs_read(0x4002, &actual_primary) ||
            actual_primary > UINT32_MAX || fiw_after(&cpu.irq_window, in.vmcs, in.vmcs, in.window_attempt,
                static_cast<uint32_t>(actual_primary), raw_reason, true, nullptr, syle::vm::vmcs_irq_write) != FIW_RECHECK)
            return bsp_fail(in.platform, __LINE__);
        cpu.irq_window_rechecked = raw_reason == 7;
    }
    if (result != LVS_EXIT || !exit_fields) {
        syle::diag::direct();
        text("OVMF.IRQ unproven_exit result="); hex(result); text(" status="); hex(cpu.native.entry_status);
        uint64_t error = 0;
        if (syle::vm::vmcs_read(0x4400, &error)) { text(" vm_instruction_error="); hex(error); }
        text(" raw_reason="); hex(raw_reason); text("\n");
        return bsp_fail(in.platform, __LINE__);
    }
    if (in.halt_enabled && in.entered_halted) {
        const syle_halt_io halt_io{
            nullptr, false,
            [](void *, uint32_t field, uint64_t *value) { return syle::vm::vmcs_read_traced(field, value); },
            syle::vm::vmcs_irq_write,
            [](void *) { (void)syle_bsp_native_commit_failed(); }
        };
        if (!syle_halt_after_entry(&cpu.halt, cpu.native.entry_status == 1 && !cpu.state.host_dirty &&
            syle_vm_host_safe() && syle_vm_irq_identity(), staged, halt_receipt, &halt_io))
            return bsp_fail(in.platform, __LINE__);
        if (halt_receipt && !cpu.halt.halted && in.observe_halt)
            syle_diag_irq(SYLE_DIAG_IRQ_WAKE, nullptr, static_cast<unsigned>(in.halt_entry_event & 255),
                          0, cpu.halt.resume_rip, cpu.firmware_apic.device.apic.irq.tpr);
    }
    auto &smp = *in.smp;
    if (in.smp_enabled)
        smp.cycle_clock_burst = smp.handoff && cpu.legacy_pic.active && !in.windowed &&
            !cpu.legacy_pic.window && !syle_exception_pending(&cpu.gp, debug_pf);
    if (in.schedule == SYLE_BSP_FIXED_GROUP)
        smp.cycle_parallel_aps = in.peer_mask;
    if (in.schedule != SYLE_BSP_SOLO)
        smp.cycle_run_peers_after_receipt = tx.defer_peers;
    smp.cycle_exit_reason = raw_reason;
    smp.cycle_exit_pending = true;
    return true;
}
}  // namespace

bool syle_bsp_execute_entry(const syle_bsp_entry *in) {
    transaction tx{*in};
    const vm_entry_ops ops{&tx, execute, settle};
    return syle_vm_ctx_entry(in->handle, &ops);
}


#ifdef SYLE_UEFI_BSP_PROVIDER
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../../hv/firmware_irq_apic.h"

syle_bsp_prepare_caps firmware_bsp_prepare_caps(void);
bool firmware_bsp_tick_disk(firmware_vm *);
bool firmware_bsp_debug_admit(firmware_vcpu_execution *);
bool firmware_bsp_pic_ready(firmware_vm *, uint64_t);
bool firmware_bsp_lint_quiet(const firmware_vm *);
bool firmware_bsp_input(firmware_vm *);
bool firmware_bsp_exception_prepare(firmware_vm *);
bool firmware_bsp_native_irq_prepare(unsigned *);
bool firmware_bsp_pic_prepare(firmware_vm *, bool *);
bool firmware_bsp_tsc_prepare(firmware_vm *);
bool firmware_bsp_idle_pic(firmware_vm *);
bool firmware_bsp_console_poll(void);
void firmware_bsp_branch(const char *);
}

namespace {
    bool prepare_irq(firmware_vm &vm, const syle_bsp_prepare_caps &caps, syle_bsp_entry &entry) noexcept {
        auto &cpu = vm.bsp;
        if (caps.disk) {
            if (syle_exception_pending(&cpu.gp, active_debug_pf(cpu, caps.debug_pf)))
                return firmware_bsp_exception_prepare(&vm);
            if (caps.native_profile && vm.interrupts.active)
                return firmware_bsp_native_irq_prepare(&entry.lapic_vector);
            if (cpu.legacy_pic.active) {
                if (caps.smp && vm.smp.handoff && !cpu.legacy_pic.window &&
                    !syle_vm_lapic_before(0, &entry.lapic_vector))
                    return false;
                return firmware_bsp_tick_disk(&vm) &&
                    (entry.lapic_vector || !entry.pic_connected || firmware_bsp_pic_prepare(&vm, &entry.staged));
            }
        }
        if (!cpu.irq_session.ready)
            return true;

        lei_snapshot snapshot{};
        uint32_t primary;
        bool priority;
        const bool log_fresh_gate = !vm.trace_quiet || cpu.irq_session.owner.pending ||
            cpu.irq_session.owner.in_service;
        if (!syle_vcpu_irq_snapshot(cpu.native.resume != 0, log_fresh_gate, &snapshot, &primary) ||
            !fiap_select(&cpu.firmware_apic.device, &cpu.irq_session, &priority))
            return false;
        if (!cpu.irq_window.ready && !fiw_init(&cpu.irq_window, caps.vmcs, caps.vmcs, primary, caps.primary)) {
            text("OVMF.IRQ prepare=window_init_rejected primary=");
            hex(primary);
            text(" caps=");
            hex(caps.primary);
            text("\n");
            return false;
        }
        const auto gate = fiw_before(&cpu.irq_window, caps.vmcs, caps.vmcs, primary,
            cpu.irq_session.owner.pending, priority, &snapshot, nullptr, syle::vm::vmcs_irq_write,
            &entry.window_attempt);
        if (!vm.trace_quiet || gate != FIW_WAIT || cpu.irq_session.owner.pending || cpu.irq_session.owner.in_service) {
            text("OVMF.IRQ window_gate="); hex(static_cast<uint64_t>(static_cast<int64_t>(gate)));
            text(" pending="); hex(cpu.irq_session.owner.pending); text(" priority_ready="); hex(priority);
            text(" actual_primary="); hex(primary); text("\n");
        }
        if (gate == FIW_FATAL)
            return false;
        entry.windowed = gate == FIW_ARMED;
        if (gate == FIW_READY) {
            if (ftis_before(&cpu.irq_session, caps.vmcs, caps.vmcs, &snapshot, nullptr,
                            syle::vm::vmcs_irq_write, &entry.irq_attempt) != FTIS_STAGED)
                return false;
            entry.staged = true;
        }
        return true;
    }
}

enum vm_round_outcome syle_round_enter_native(firmware_vm *vm, uint64_t remaining, uint64_t *consumed) {
    auto &cpu = vm->bsp;
    auto &smp = vm->smp;
    const auto caps = firmware_bsp_prepare_caps();
    auto fail = [vm](unsigned line) {
        bsp_fail(vm, line);
        return VM_ROUND_FAILED;
    };
    if (vm->observed_exits == UINT64_MAX)
        return fail(__LINE__);
    vm->trace_quiet = vm->observed_exits >= 16 && (vm->observed_exits & 255) != 0;
    syle_diag_set_quiet(cpu.irq_session.ready);
    if (caps.native_profile && caps.schedule != SYLE_BSP_SOLO && vm->trace_quiet)
        syle_diag_set_quiet(true);
    if (!syle::diag::ok() || !syle_vm_clock_sync_vm(vm) || !firmware_bsp_tick_disk(vm) || cpu.firmware_apic.failed ||
        !fag_valid(&cpu.firmware_apic.device))
        return fail(__LINE__);

    uint64_t flags;
    if (!firmware_bsp_debug_admit(&cpu) || !syle::vm::vmcs_read(0x6820, &flags) ||
        (flags & 0x100) || !firmware_bsp_pic_ready(vm, flags))
        return fail(__LINE__);
    uint64_t entry_event, vectoring, pending;
    const auto *debug_pf = active_debug_pf(cpu, caps.debug_pf);
    const uint64_t expected_exception =
        caps.native_profile && syle_exception_pending(&cpu.gp, debug_pf)
            ? syle_exception_info(debug_pf)
            : 0;
    if (cpu.firmware_apic.device.lint0_extint_deasserted &&
        (!firmware_bsp_lint_quiet(vm) || !syle::vm::vmcs_read(0x4016, &entry_event) ||
         entry_event != expected_exception ||
         (cpu.native.resume && (!syle::vm::vmcs_read(0x4408, &vectoring) ||
            (vectoring & (cpu.irq_session.ready ? UINT64_C(0x80000000) : UINT64_MAX)))) ||
         !syle::vm::vmcs_read(0x6822, &pending) || pending)) {
        text("OVMF.CLOCK_APIC reject=lint0_entry_contract\n");
        return fail(__LINE__);
    }
    if (caps.disk && cpu.legacy_pic.active && !firmware_bsp_input(vm)) {
        text("OVMF.DISK input_before_reservation_failed\n");
        return fail(__LINE__);
    }

    syle_bsp_entry entry{};
    entry.handle = vm->vm_handle;
    entry.platform = vm;
    entry.cpu = &cpu;
    entry.smp = &smp;
    entry.vmcs = caps.vmcs;
    entry.remaining = remaining;
    entry.consumed = consumed;
    entry.observed = &vm->observed_exits;
    entry.diagnostic_reason = caps.reason;
    entry.schedule = caps.schedule;
    entry.parallel_l1 = smp.cycle_parallel_l1;
    entry.schedule_peers = caps.schedule == SYLE_BSP_FIXED_GROUP || smp.cycle_schedule_peers;
    entry.force_serial = caps.force_serial;
    entry.classify_nested_register = caps.nested_register;
    entry.native_irq = caps.native_profile ? &vm->interrupts.active : nullptr;
    entry.disk = caps.disk;
    entry.native_paging = caps.native_profile;
    entry.smp_enabled = caps.smp;
    entry.halt_enabled = caps.halt;
    entry.observe_halt = caps.observe_halt;
    entry.debug_pf = caps.debug_pf;
    entry.peer_mask = caps.schedule == SYLE_BSP_FIXED_GROUP ? smp.cycle_parallel_aps : 0;
    if (caps.park_for_peers) {
        const auto current = cpu.firmware_apic.reference;
        if (vm->interrupts.active && entry.peer_mask && cpu.lapic.irq.tpr >= 0xd0 && !cpu.halt.halted &&
            *caps.reason != 40 && *caps.reason != 52) {
            if (!smp.priority_slots)
                smp.priority_start = current;
            if (smp.priority_slots < 7 && current - smp.priority_start < 2500) {
                ++smp.priority_slots;
                entry.peer_mask = 0;
            } else {
                smp.priority_slots = 0;
            }
        } else {
            smp.priority_slots = 0;
        }
    }

    entry.pic_connected = !(caps.smp && smp.handoff && smp.imcr) ||
        ((cpu.lapic.irq.svr & 0x100) && (cpu.lapic.lvt[3] & 0x10700) == 0x700);
    if (!prepare_irq(*vm, caps, entry)) {
        text("OVMF.IRQ BSP admission failed\n");
        return fail(__LINE__);
    }
    if (!firmware_bsp_tsc_prepare(vm)) {
        text("OVMF.TSC BSP admission failed\n");
        return fail(__LINE__);
    }
    uint64_t quantum = UINT64_C(1) << 24;
    if (caps.smp && smp.handoff)
        quantum = UINT64_C(1) << 20;
    if (caps.smp && caps.native_profile && vm->interrupts.native_pause)
        quantum = UINT64_C(1) << 17;
    const auto ticks = quantum >> caps.timer_shift;
    if (!syle::vm::vmcs_write(0x482e, ticks ? ticks : 1))
        return fail(__LINE__);

    if (!cpu.legacy_pic.active && cpu.irq_session.ready) {
        uint64_t read_info, error, length;
        uint64_t expected = entry.staged ? UINT64_C(0x80000020) : 0;
        if (caps.native_profile) {
            if (syle_exception_pending(&cpu.gp, debug_pf))
                expected = syle_exception_info(debug_pf);
            else if (entry.lapic_vector == 2)
                expected = UINT64_C(0x80000202);
            else if (entry.lapic_vector)
                expected = UINT64_C(0x80000000) | entry.lapic_vector;
        }
        if (!syle_vm_irq_identity() || !syle::vm::vmcs_read(0x4016, &read_info) ||
            !syle::vm::vmcs_read(0x4018, &error) || !syle::vm::vmcs_read(0x401a, &length) ||
            read_info != expected || error || length)
            return fail(__LINE__);
        if (entry.staged) {
            text("OVMF.IRQ staged_entry_readback="); hex(read_info);
            text(" error_length_zero1 VMCS_profile_verified1\n");
        }
    }
    if (!syle::diag::ok()) {
        syle_bsp_native_commit_failed();
        return fail(__LINE__);
    }
    if (caps.halt) {
        const auto raw_read = [](void *, uint32_t field, uint64_t *value) {
            return syle::vm::vmcs_read(field, value);
        };
        if (!syle_halt_entry_check(&cpu.halt, nullptr, raw_read)) {
            text("OVMF.HLT entry_state_rejected\n");
            syle_bsp_native_commit_failed();
            return fail(__LINE__);
        }
        entry.entered_halted = cpu.halt.halted;
        if (caps.park_for_peers && entry.entered_halted && entry.peer_mask && vm->interrupts.active &&
            !entry.lapic_vector && !syle_exception_pending(&cpu.gp, debug_pf) && !entry.staged && !entry.windowed &&
            !cpu.legacy_pic.window) {
            firmware_bsp_branch("halt_run_peers");
            return firmware_bsp_group(entry.schedule, entry.peer_mask, nullptr) ? VM_ROUND_CONTINUE : fail(__LINE__);
        }
        if (caps.runtime_smp && caps.cpu_count > 8 && entry.entered_halted && smp.handoff && cpu.legacy_pic.active &&
            !entry.staged && !entry.lapic_vector && !cpu.legacy_pic.window && !syle_exception_pending(&cpu.gp, debug_pf)) {
            if (entry.pic_connected && !firmware_bsp_idle_pic(vm))
                return fail(__LINE__);
            firmware_bsp_branch("skip_idle_bsp");
            ++smp.idle_bsp_skips;
            if (entry.schedule == SYLE_BSP_RUNTIME_GROUP && !firmware_bsp_group(entry.schedule, 0, nullptr))
                return fail(__LINE__);
            return VM_ROUND_CONTINUE;
        }
    }
    if (caps.console && (caps.disk ? !cpu.legacy_pic.active && !firmware_bsp_input(vm) : !firmware_bsp_console_poll())) {
        text("OVMF.CONSOLE input_error\n");
        return fail(__LINE__);
    }
    if (caps.observe_halt && entry.entered_halted)
        (void)syle::vm::vmcs_read(0x4016, &entry.halt_entry_event);

    if (!firmware_vcpu_entry_events_valid(&cpu))
        return fail(__LINE__);
    firmware_bsp_branch("run_bsp");
    cpu.native.entry_status = UINT32_MAX;
    return syle_bsp_execute_entry(&entry) ? VM_ROUND_CONTINUE : fail(__LINE__);
}
#endif
