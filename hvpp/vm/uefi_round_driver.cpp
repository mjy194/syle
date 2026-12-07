#include "uefi_round_driver.hpp"
#include "ap_runtime.h"
#include "firmware_dispatch.h"
#include "hv_access.h"
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../../hv/core/firmware_ap.h"

bool syle_round_begin(firmware_vm *);
bool syle_round_service_devices(firmware_vm *);
syle_uefi_round_caps syle_round_capabilities(const firmware_vm *);
bool syle_round_peer_backoff(firmware_vm *, unsigned);
syle_uefi_peer_state syle_round_peer_state(const firmware_vm *, unsigned);
void syle_round_peer_pmu(firmware_ap_cpu *);
bool syle_round_step_peer(firmware_vm *);
bool syle_round_run_runtime_group(firmware_vm *);
bool syle_round_run_fixed_group(firmware_vm *, uint64_t, uint64_t);
void firmware_bsp_branch(const char *);
bool syle_round_prepare_nested(firmware_vm *, bool *idle);
void syle_round_note_nested_entry(firmware_vm *);
vm_round_outcome syle_round_enter_native(firmware_vm *, uint64_t, uint64_t *);
bool syle_round_clock_enter(firmware_vm *);
bool syle_round_dispatch_primary(firmware_vm *, uint64_t);
void syle_round_after_exit_diagnostics(firmware_vm *);
bool syle_round_platform_poweroff(firmware_vm *);
void syle_round_failure(firmware_vm *, unsigned);
}

namespace {
    vm_round_outcome fail(firmware_vm &vm, unsigned line) {
        syle_round_failure(&vm, line);
        return VM_ROUND_FAILED;
    }

    bool begin_run(void *context) {
        auto &vm = *static_cast<firmware_vm *>(context);
        if (syle_round_begin(&vm))
            return true;
        fail(vm, __LINE__);
        return false;
    }

    vm_round_outcome service_cycle(void *context, uint64_t, uint64_t *consumed) {
        auto &vm = *static_cast<firmware_vm *>(context);
        vm.smp.cycle_exit_pending = false;
        *consumed = 1;
        if (!syle_round_service_devices(&vm))
            return fail(vm, __LINE__);
        const auto caps = syle_round_capabilities(&vm);
        if (caps.immediate_power && (vm.platform_control.reboot || caps.poweroff))
            return vm.platform_control.reboot ? VM_ROUND_RESET : VM_ROUND_POWER_OFF;
        return VM_ROUND_CONTINUE;
    }

    syle_uefi_peer_decision probe_peer(firmware_vm &vm, const syle_uefi_round_caps &caps, unsigned id) {
        if (syle_round_peer_backoff(&vm, id))
            return SYLE_UEFI_PEER_SKIP;
        vm.selected_ap = id;
        auto &ap = vm.aps[id - 1];
        auto &lapic = ap.execution.lapic;
        const auto nested = syle_round_peer_state(&vm, id);
        uint8_t vector;
        if (caps.native_irq_policy) {
            if (nested.suspended && nested.halted) {
                syle_round_peer_pmu(&ap);
                if (!syle_vm_poll_lapic(id))
                    return SYLE_UEFI_PEER_ERROR;
                if (!lapic.nmi_pending && (!nested.halt_if || !guest_apic_select(&lapic, &vector)))
                    return SYLE_UEFI_PEER_SKIP;
            }
            if (ap.spin_retry > vm.bsp.firmware_apic.reference && !lapic.nmi_pending &&
                !guest_apic_select(&lapic, &vector))
                return SYLE_UEFI_PEER_SKIP;
        }
        if (caps.runtime_smp && ap.pause_until > vm.bsp.firmware_apic.reference)
            return SYLE_UEFI_PEER_SKIP;

        if (vm.smp.handoff && !ap.initialized && !ap.runnable && (ap.halt_if || lapic.nmi_pending)) {
            if (!syle_vm_poll_lapic(id))
                return SYLE_UEFI_PEER_ERROR;
            ap.runnable = lapic.nmi_pending || guest_apic_select(&lapic, &vector);
        }
        if (!ap.runnable)
            return SYLE_UEFI_PEER_SKIP;
        return caps.fixed_parallel && id < caps.host_cpus && vm.smp.handoff && vm.bsp.legacy_pic.active &&
                   !nested.primary_suspended && !nested.suspended ? SYLE_UEFI_PEER_GROUP : SYLE_UEFI_PEER_RUN;
    }

    vm_round_outcome schedule_peers(void *context, uint64_t, uint64_t *) {
        auto &vm = *static_cast<firmware_vm *>(context);
        auto &smp = vm.smp;
        const auto plan = syle_round_capabilities(&vm);
        if (!plan.count)
            return VM_ROUND_CONTINUE;
        const bool runtime = plan.runtime_parallel && smp.handoff && vm.bsp.legacy_pic.active;
        if (plan.count > SYLE_GUEST_MAX_VCPUS || (plan.count > 1 && !vm.aps) || (plan.rotate && !runtime && smp.ap_cursor >= plan.count))
            return fail(vm, __LINE__);
        bool schedule = true;
        if (plan.nested_first && plan.count > 4) {
            unsigned interval = plan.nested_second ? 1 : 8;
            if (plan.host_cpus > 4)
                interval = plan.nested_last ? (plan.host_cpus + 3) / 4 : 8;
            schedule = (smp.nested_bsp_turn++ % interval) == 0;
        }
        __uint128_t grouped{};
        if (!runtime) {
            const unsigned first = plan.rotate ? smp.ap_cursor : 0;
            const unsigned budget = plan.rotate && smp.handoff && plan.count > 8 ? 8 : plan.count;
            unsigned runs = 0;
            for (unsigned offset = 0; offset + 1 < plan.count; ++offset) {
                unsigned id = 1 + first + offset;
                if (id >= plan.count)
                    id -= plan.count - 1;
                const auto decision = probe_peer(vm, plan, id);
                if (decision == SYLE_UEFI_PEER_ERROR)
                    return fail(vm, __LINE__);
                if (decision == SYLE_UEFI_PEER_GROUP) {
                    grouped |= static_cast<__uint128_t>(1) << id;
                    continue;
                }
                if (decision != SYLE_UEFI_PEER_RUN)
                    continue;
                if (!syle_round_step_peer(&vm))
                    return fail(vm, __LINE__);
                if (plan.rotate && ++runs == budget) {
                    smp.ap_cursor = id == plan.count - 1 ? 0 : id;
                    break;
                }
            }
            vm.selected_ap = 1;
        }
        if (plan.runtime_parallel) {
            smp.cycle_parallel_l1 = runtime;
            smp.cycle_schedule_peers = schedule;
        } else if (plan.fixed_parallel) {
            smp.cycle_parallel_aps = grouped;
        }
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome run_primary(void *context, uint64_t remaining, uint64_t *consumed) {
        auto &vm = *static_cast<firmware_vm *>(context);
        const auto caps = syle_round_capabilities(&vm);
        if (caps.runtime_smp && vm.bsp_halted) {
            firmware_bsp_branch("bsp_parked");
            return !caps.runtime_parallel || syle_round_run_runtime_group(&vm) ?
                       VM_ROUND_YIELD : fail(vm, __LINE__);
        }
        if (!caps.nested_suspended)
            return syle_round_enter_native(&vm, remaining, consumed);

        if (caps.runtime_parallel && vm.smp.cycle_schedule_peers && !syle_round_run_runtime_group(&vm))
            return fail(vm, __LINE__);
        bool idle{};
        if (!syle_round_prepare_nested(&vm, &idle))
            return fail(vm, __LINE__);
        if (!idle) {
            syle_round_note_nested_entry(&vm);
            if (!vm.nested_ops.enter_l2_slice ||
                vm.nested_ops.enter_l2_slice(vm.nested_ops.ctx, 0, 1, nullptr) != SYLE_NESTED_CONTINUE)
                return fail(vm, __LINE__);
        }
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome clock_burst(void *context, uint64_t, uint64_t *consumed) {
        auto &vm = *static_cast<firmware_vm *>(context);
        if (vm.smp.cycle_exit_pending && vm.smp.cycle_clock_burst) {
            const vm_burst_ops burst{
                &vm,
                [](void *raw) {
                    const auto *vm = static_cast<const firmware_vm *>(raw);
                    const auto read_ctx = [](void *, uint32_t field, uint64_t *value) {
                        return syle::vm::vmcs_read(field, value);
                    };
                    return syle_ap_clock_read_exit(vm->smp.cycle_exit_reason, nullptr, read_ctx);
                },
                [](void *raw) {
                    auto *vm = static_cast<firmware_vm *>(raw);
                    return syle_bsp_dispatch_receipt(vm, vm->smp.cycle_exit_reason);
                },
                [](void *raw) { return syle_round_clock_enter(static_cast<firmware_vm *>(raw)); },
            };
            if (!syle_vm_ctx_burst(vm.vm_handle, &burst, syle::uefi_round::clock_burst_limit,
                                   &vm.observed_exits, consumed))
                return fail(vm, __LINE__);
        }
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome complete_peers(void *context, uint64_t, uint64_t *) {
        auto &vm = *static_cast<firmware_vm *>(context);
        auto &smp = vm.smp;
        if (!smp.cycle_exit_pending)
            return VM_ROUND_CONTINUE;
        const auto caps = syle_round_capabilities(&vm);
        if (caps.runtime_parallel) {
            if (smp.cycle_parallel_l1 && smp.cycle_schedule_peers) {
                if ((smp.cycle_run_peers_after_receipt || (smp.local_ap_turn && caps.count > caps.host_cpus)) &&
                    !syle_round_run_runtime_group(&vm))
                    return fail(vm, __LINE__);
                smp.local_ap_turn = !smp.local_ap_turn;
            }
            return VM_ROUND_CONTINUE;
        }
        if (!caps.fixed_parallel || !smp.cycle_run_peers_after_receipt)
            return VM_ROUND_CONTINUE;
        if (caps.count > SYLE_GUEST_MAX_VCPUS || !vm.aps)
            return fail(vm, __LINE__);
        auto candidates = smp.cycle_parallel_aps;
        unsigned ready = 0;
        if (caps.group_deferred) {
            for (unsigned id = 1; id < caps.count; ++id) {
                const auto bit = static_cast<__uint128_t>(1) << id;
                if (!(candidates & bit))
                    continue;
                if (vm.aps[id - 1].runnable)
                    ++ready;
                else
                    candidates &= ~bit;
            }
        }
        if (ready > 1)
            return syle_round_run_fixed_group(&vm, static_cast<uint64_t>(candidates),
                                              static_cast<uint64_t>(candidates >> 64)) ?
                       VM_ROUND_CONTINUE : fail(vm, __LINE__);
        for (unsigned id = 1; id < caps.count; ++id) {
            if (!(candidates & (static_cast<__uint128_t>(1) << id)))
                continue;
            vm.selected_ap = id;
            if (vm.aps[id - 1].runnable && !syle_round_step_peer(&vm))
                return fail(vm, __LINE__);
        }
        vm.selected_ap = 1;
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome dispatch_primary(void *context, uint64_t, uint64_t *) {
        auto &vm = *static_cast<firmware_vm *>(context);
        auto &smp = vm.smp;
        if (!smp.cycle_exit_pending)
            return VM_ROUND_CONTINUE;
        if (!syle_round_dispatch_primary(&vm, smp.cycle_exit_reason))
            return fail(vm, __LINE__);
        vm.bsp.native.resume = 1;
        ++vm.observed_exits;
        smp.cycle_exit_pending = false;
        syle_round_after_exit_diagnostics(&vm);
        const auto caps = syle_round_capabilities(&vm);
        if (caps.poweroff) {
            if (caps.immediate_power)
                return VM_ROUND_POWER_OFF;
            if (!syle_round_platform_poweroff(&vm))
                return fail(vm, __LINE__);
        }
        if (caps.io_failed)
            return fail(vm, __LINE__);
        if (vm.platform_control.reboot)
            return caps.immediate_power ? VM_ROUND_RESET : fail(vm, __LINE__);
        return VM_ROUND_CONTINUE;
    }
}

bool syle_uefi_round_bind(firmware_vm *vm, vm_run_ops *out) {
    if (!vm || !out)
        return false;
    *out = {vm, begin_run, {service_cycle, schedule_peers, run_primary, clock_burst, complete_peers, dispatch_primary},
            syle::uefi_round::completion_allowance};
    return true;
}
