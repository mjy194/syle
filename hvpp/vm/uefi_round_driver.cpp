#include "uefi_round_driver.hpp"
#include "../../hv/core/firmware_smp.h"

namespace {
    vm_round_outcome fail(syle_uefi_round_io &io, unsigned line) {
        io.failure(io.ctx, line);
        return VM_ROUND_FAILED;
    }

    bool begin_run(void *context) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        if (io.begin(io.ctx))
            return true;
        fail(io, __LINE__);
        return false;
    }

    vm_round_outcome service_cycle(void *context, uint64_t, uint64_t *consumed) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        io.smp->cycle_exit_pending = false;
        *consumed = 1;
        if (!io.service_devices(io.ctx))
            return fail(io, __LINE__);
        return io.before_entry(io.ctx);
    }

    vm_round_outcome schedule_peers(void *context, uint64_t, uint64_t *) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        syle_uefi_peer_plan plan{};
        io.peer_plan(io.ctx, &plan);
        if (!plan.count)
            return VM_ROUND_CONTINUE;

        bool schedule = true;
        if (plan.count > 128 || !plan.publish ||
            (!plan.runtime_parallel && (!plan.select || !plan.probe || !plan.step)) ||
            (plan.rotate && !plan.runtime_parallel && (!plan.cursor || *plan.cursor >= plan.count)))
            return fail(io, __LINE__);
        if (plan.nested_l1_launched && plan.count > 4) {
            if (!plan.nested_turn)
                return fail(io, __LINE__);
            unsigned interval = plan.nested_second_launched ? 1 : 8;
            if (plan.host_cpus > 4)
                interval = plan.nested_last_launched ? (plan.host_cpus + 3) / 4 : 8;
            schedule = ((*plan.nested_turn)++ % interval) == 0;
        }
        uint64_t grouped[2]{};
        if (!plan.runtime_parallel) {
            const unsigned first = plan.rotate ? *plan.cursor : 0;
            const unsigned budget = plan.rotate && plan.post_handoff && plan.count > 8 ? 8 : plan.count;
            unsigned runs = 0;
            for (unsigned offset = 0; offset + 1 < plan.count; ++offset) {
                unsigned id = 1 + first + offset;
                if (id >= plan.count)
                    id -= plan.count - 1;
                const auto decision = plan.probe(io.ctx, id);
                if (decision == SYLE_UEFI_PEER_ERROR)
                    return fail(io, __LINE__);
                if (decision == SYLE_UEFI_PEER_GROUP) {
                    grouped[id / 64] |= UINT64_C(1) << (id % 64);
                    continue;
                }
                if (decision != SYLE_UEFI_PEER_RUN)
                    continue;
                if (!plan.step(io.ctx))
                    return fail(io, __LINE__);
                if (plan.rotate && ++runs == budget) {
                    *plan.cursor = id == plan.count - 1 ? 0 : id;
                    break;
                }
            }
            plan.select(io.ctx, 1);
        }
        plan.publish(io.ctx, plan.runtime_parallel, schedule, grouped[0], grouped[1]);
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome run_primary(void *context, uint64_t remaining, uint64_t *consumed) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        switch (io.primary_route(io.ctx)) {
        case SYLE_UEFI_PRIMARY_PARKED:
            return io.service_parked(io.ctx) ? VM_ROUND_YIELD : fail(io, __LINE__);
        case SYLE_UEFI_PRIMARY_NESTED:
            return io.resume_nested(io.ctx) ? VM_ROUND_CONTINUE : fail(io, __LINE__);
        case SYLE_UEFI_PRIMARY_NATIVE:
            return io.enter_native(io.ctx, remaining, consumed);
        }
        return fail(io, __LINE__);
    }

    vm_round_outcome clock_burst(void *context, uint64_t, uint64_t *consumed) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        syle_vm_handle vm{};
        vm_burst_ops burst{};
        uint64_t *observed{};
        if (io.clock_burst(io.ctx, &vm, &burst, &observed) &&
            !syle_vm_ctx_burst(vm, &burst, syle::uefi_round::clock_burst_limit, observed, consumed))
            return fail(io, __LINE__);
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome complete_peers(void *context, uint64_t, uint64_t *) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        if (!io.smp->cycle_exit_pending)
            return VM_ROUND_CONTINUE;
        syle_uefi_peer_completion peers{};
        io.peer_completion(io.ctx, &peers);
        if (peers.runtime_parallel) {
            if (peers.scheduled) {
                if (!peers.local_turn || !peers.run_runtime_group)
                    return fail(io, __LINE__);
                if ((peers.after_receipt || (*peers.local_turn && peers.count > peers.host_cpus)) &&
                    !peers.run_runtime_group(io.ctx))
                    return fail(io, __LINE__);
                *peers.local_turn = !*peers.local_turn;
            }
            return VM_ROUND_CONTINUE;
        }
        if (!peers.after_receipt)
            return VM_ROUND_CONTINUE;
        if (peers.count > 128 || !peers.runnable || !peers.select || !peers.step)
            return fail(io, __LINE__);
        unsigned ready = 0;
        if (peers.group) {
            for (unsigned id = 1; id < peers.count; ++id) {
                const auto bit = UINT64_C(1) << (id % 64);
                if (peers.candidates[id / 64] & bit) {
                    if (peers.runnable(io.ctx, id))
                        ++ready;
                    else
                        peers.candidates[id / 64] &= ~bit;
                }
            }
        }
        if (ready > 1)
            return peers.group(io.ctx, peers.candidates[0], peers.candidates[1]) ?
                VM_ROUND_CONTINUE : fail(io, __LINE__);
        for (unsigned id = 1; id < peers.count; ++id) {
            if (!(peers.candidates[id / 64] & (UINT64_C(1) << (id % 64))))
                continue;
            peers.select(io.ctx, id);
            if (peers.runnable(io.ctx, id) && !peers.step(io.ctx))
                return fail(io, __LINE__);
        }
        peers.select(io.ctx, 1);
        return VM_ROUND_CONTINUE;
    }

    vm_round_outcome dispatch_primary(void *context, uint64_t, uint64_t *) {
        auto &io = *static_cast<syle_uefi_round_io *>(context);
        if (!io.smp->cycle_exit_pending)
            return VM_ROUND_CONTINUE;
        if (!io.dispatch_exit(io.ctx, io.smp->cycle_exit_reason))
            return fail(io, __LINE__);
        *io.resume = 1;
        ++*io.observed;
        io.smp->cycle_exit_pending = false;
        return io.after_exit(io.ctx);
    }
}

bool syle_uefi_round_build(syle_uefi_round_io *io, vm_run_ops *out) {
    if (!io || !out || !io->ctx || !io->smp || !io->resume || !io->observed || !io->begin ||
        !io->service_devices || !io->before_entry || !io->peer_plan || !io->primary_route ||
        !io->service_parked || !io->resume_nested || !io->enter_native ||
        !io->clock_burst || !io->peer_completion ||
        !io->dispatch_exit || !io->after_exit || !io->failure)
        return false;
    *out = {io, begin_run, {service_cycle, schedule_peers, run_primary, clock_burst, complete_peers, dispatch_primary},
            syle::uefi_round::completion_allowance};
    return true;
}

extern "C" void syle_plan_peer_completion(struct firmware_smp_state *smp,struct syle_uefi_peer_completion *plan,
                                          const struct syle_peer_completion_ops *ops){
    plan->count=ops->count;
    if(ops->run_runtime_group){
        plan->runtime_parallel=smp->cycle_parallel_l1;
        plan->scheduled=smp->cycle_schedule_peers;
        plan->after_receipt=plan->runtime_parallel&&smp->cycle_run_peers_after_receipt;
        plan->local_turn=&smp->local_ap_turn;
        plan->host_cpus=ops->host_cpus;
        plan->run_runtime_group=ops->run_runtime_group;
        return;
    }
    plan->after_receipt=smp->cycle_run_peers_after_receipt;
    plan->candidates[0]=static_cast<uint64_t>(smp->cycle_parallel_aps);
    plan->candidates[1]=static_cast<uint64_t>(smp->cycle_parallel_aps>>64);
    plan->select=ops->select;
    plan->runnable=ops->runnable;
    plan->step=ops->step;
    plan->group=ops->group;
}
