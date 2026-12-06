#include "../vm/uefi_round_driver.h"

#include <cassert>
#include "../../hv/core/firmware_smp.h"

struct fixture {
    unsigned cursor{}, turn{}, selected{}, probed{}, stepped{}, dispatches{}, failures{}, completed{};
    unsigned count{};
    firmware_smp_state smp{};
    uint32_t resume{};
    uint64_t observed{};
    uint64_t low{}, high{};
    bool local_turn{}, defer{}, schedule{}, parallel{}, fail_dispatch{};
    syle_uefi_primary_route route{SYLE_UEFI_PRIMARY_NATIVE};
};

static fixture &state(void *ctx) { return *static_cast<fixture *>(ctx); }
static bool yes(void *) { return true; }
static vm_round_outcome pass(void *) { return VM_ROUND_CONTINUE; }
static void select(void *ctx, unsigned id) { state(ctx).selected = id; }
static syle_uefi_peer_decision probe(void *ctx, unsigned id) {
    auto &s = state(ctx);
    ++s.probed;
    s.selected = id;
    return s.defer ? SYLE_UEFI_PEER_GROUP : SYLE_UEFI_PEER_RUN;
}
static bool step(void *ctx) { ++state(ctx).stepped; return true; }
static void publish(void *ctx, bool parallel, bool schedule, uint64_t low, uint64_t high) {
    auto &s = state(ctx);
    assert(s.parallel == parallel);
    s.schedule = schedule;
    s.low = low;
    s.high = high;
}
static void peers(void *ctx, syle_uefi_peer_plan *out) {
    auto &s = state(ctx);
    *out = {s.count, 4, true, true, s.parallel, s.parallel, false, false, &s.cursor, &s.turn,
            select, probe, step, publish};
}
static syle_uefi_primary_route route(void *ctx) { return state(ctx).route; }
static vm_round_outcome enter(void *ctx, uint64_t, uint64_t *used) {
    assert(*used == 1);
    state(ctx).smp.cycle_exit_pending = true;
    state(ctx).smp.cycle_exit_reason = 42;
    return VM_ROUND_CONTINUE;
}
static bool no_burst(void *, syle_vm_handle *, vm_burst_ops *, uint64_t **) { return false; }
static bool complete(void *ctx) { ++state(ctx).completed; return true; }
static void completion(void *ctx, syle_uefi_peer_completion *out) {
    auto &s = state(ctx);
    out->runtime_parallel = out->scheduled = out->after_receipt = true;
    out->local_turn = &s.local_turn;
    out->run_runtime_group = complete;
}
static bool dispatch(void *ctx, uint64_t reason) {
    assert(reason == 42);
    ++state(ctx).dispatches;
    return !state(ctx).fail_dispatch;
}
static void fail(void *ctx, unsigned line) { assert(line); ++state(ctx).failures; }
bool syle_vm_ctx_burst(syle_vm_handle, const vm_burst_ops *, uint32_t, uint64_t *, uint64_t *) {
    assert(false);
    return false;
}

int main() {
    fixture s;
    syle_uefi_round_io io{&s, &s.smp, &s.resume, &s.observed, yes, yes, pass, peers, route, yes, yes, enter,
                         no_burst, completion, dispatch, pass, fail};
    vm_run_ops ops{};
    assert(syle_uefi_round_build(&io, &ops) && ops.begin(ops.context));
    uint64_t used = 0;
    const auto stage = [&](unsigned i) { return ops.stages[i](ops.context, 64, &used); };
    s.count = 16;
    assert(stage(0) == VM_ROUND_CONTINUE && used == 1);
    assert(stage(1) == VM_ROUND_CONTINUE && s.stepped == 8 && s.cursor == 8 && s.selected == 1);
    s.defer = true;
    s.count = 128;
    assert(stage(1) == VM_ROUND_CONTINUE && s.low == UINT64_MAX - 1 && s.high == UINT64_MAX);
    s.parallel = true;
    s.count = 6;
    assert(stage(1) == VM_ROUND_CONTINUE && s.schedule && s.turn == 1);
    assert(stage(1) == VM_ROUND_CONTINUE && !s.schedule && s.turn == 2);
    assert(stage(4) == VM_ROUND_CONTINUE && s.completed == 0);
    assert(stage(5) == VM_ROUND_CONTINUE && s.dispatches == 0);
    s.route = SYLE_UEFI_PRIMARY_PARKED;
    assert(stage(2) == VM_ROUND_YIELD && !s.smp.cycle_exit_pending);
    s.route = SYLE_UEFI_PRIMARY_NESTED;
    assert(stage(2) == VM_ROUND_CONTINUE && !s.smp.cycle_exit_pending);
    s.route = SYLE_UEFI_PRIMARY_NATIVE;
    assert(stage(2) == VM_ROUND_CONTINUE && s.smp.cycle_exit_pending);
    assert(stage(4) == VM_ROUND_CONTINUE && s.completed == 1);
    s.fail_dispatch = true;
    assert(stage(5) == VM_ROUND_FAILED && s.failures == 1 && s.smp.cycle_exit_pending && !s.resume && !s.observed);
    s.fail_dispatch = false;
    assert(stage(5) == VM_ROUND_CONTINUE && !s.smp.cycle_exit_pending && s.dispatches == 2 && s.resume == 1 && s.observed == 1);
}
