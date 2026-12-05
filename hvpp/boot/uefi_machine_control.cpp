#include "uefi_machine_control.hpp"
#include <stddef.h>
static_assert(offsetof(syle_uefi_control_io, round) == 0);

extern "C" bool hv_management_register(const guest_backend *, void *, const hv_instance_resources *, void *);

namespace {
    auto &io_for(void *ctx) {
        return *reinterpret_cast<syle_uefi_control_io *>(static_cast<syle_uefi_round_io *>(ctx));
    }

    int prepare(void *ctx, uint64_t profile) {
        auto &io = io_for(ctx);
        if (io.state->owned || io.state->generation == UINT64_MAX)
            return 1;
        return io.prepare(io.ctx, profile);
    }

    int start(void *ctx) {
        auto &io = io_for(ctx);
        if (!io.state->prepared || io.state->failed)
            return 1;
        return io.start(io.ctx);
    }

    int stop(void *ctx) {
        auto &io = io_for(ctx);
        return io.stop_in_host(io.ctx);
    }

    int release(void *ctx) {
        auto &io = io_for(ctx);
        return io.release(io.ctx);
    }

    int send(void *ctx, uint8_t value) {
        return ctx ? firmware_control_send(io_for(ctx).state, value) : -SYLE_GUEST_EBACKEND;
    }

    int recv(void *ctx) {
        return ctx ? firmware_control_recv(io_for(ctx).state) : -SYLE_GUEST_EBACKEND;
    }

    int space(void *ctx) {
        return ctx ? firmware_control_space(io_for(ctx).state) : -SYLE_GUEST_EBACKEND;
    }

    constexpr guest_backend backend{prepare, start, stop, release, send, recv, space};
}

bool syle_uefi_machine_install() {
    auto *io = syle_uefi_control_provider();
    if (!io || !io->ctx || !io->state || io->state->installed || !io->ready || !io->ready(io->ctx) ||
        !io->prepare || !io->start || !io->stop_in_host || !io->release || !io->installed ||
        !io->profile || !io->quiesce || !io->flush || !io->release_devices || !io->drain ||
        !io->snapshot || !io->entries || !io->stopped || !io->failure)
        return false;
    syle_uefi_control_profile profile{};
    io->profile(io->ctx, &profile);
    vm_run_ops execution{};
    if (!profile.lane_count || !syle_uefi_round_build(&io->round, &execution) ||
        !hv_management_register(&backend, &io->round, &io->resources, io->resource_context) ||
        !syle_hv_bind_lane_access(profile.lane_count, &io->lane) ||
        !syle_vm_bind_execution(&execution, syle::uefi_control::run_budget))
        return false;
    io->installed(io->ctx);
    io->state->installed = true;
    return true;
}

bool syle_uefi_control_configure(syle_uefi_control_io *io) {
    syle_uefi_control_profile profile{};
    io->profile(io->ctx, &profile);
    profile.machine.generation = io->state->generation;
    return syle_uefi_machine_configure(&profile.machine, io->ctx, io->quiesce, io->flush, io->release_devices);
}

int syle_uefi_control_run(syle_uefi_control_io *io, bool resuming) {
    if ((!syle_uefi_machine_is_configured() &&
         (resuming || io->state->running || !syle_uefi_control_configure(io))) ||
        syle_uefi_machine_is_faulted()) {
        io->failure(io->ctx, __LINE__);
        return 1;
    }
    vm_run_result result{};
    if (syle_vm_run(&io->round, &result))
        return 0;
    io->failure(io->ctx, __LINE__);
    return 1;
}

int syle_uefi_control_stop(syle_uefi_control_io *io) {
    auto &s = *io->state;
    if (s.prepared && !s.failed && !s.paused) {
        if (!io->drain(io->ctx) ||
            !(s.running ? syle_uefi_machine_quiesce() : io->quiesce(io->ctx)) ||
            !(s.running ? syle_uefi_machine_flush_storage() : io->flush(io->ctx)) ||
            !io->snapshot(io->ctx, &s.stop_hash)) {
            s.failed = true;
            return 1;
        }
        s.entries_at_stop = io->entries(io->ctx);
        s.paused = true;
        s.running = false;
        io->stopped(io->ctx);
    } else if (s.running) {
        if (!syle_uefi_machine_quiesce()) {
            s.failed = true;
            return 1;
        }
        s.running = false;
    }
    return 0;
}

bool syle_uefi_control_reap(syle_uefi_control_io *io) {
    /* Early preparation failure may precede coordinator registration. */
    return syle_uefi_machine_reap() && io->release_devices(io->ctx);
}

bool syle_uefi_control_resume(syle_uefi_control_io *io, uint64_t *resume_hash) {
    const auto &s = *io->state;
    if (!s.paused)
        return true;
    if (io->entries(io->ctx) == s.entries_at_stop && io->snapshot(io->ctx, resume_hash) &&
        *resume_hash == s.stop_hash && syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted())
        return true;
    io->failure(io->ctx, __LINE__);
    return false;
}

int syle_uefi_control_prepare(syle_uefi_control_io *io, uint64_t profile) {
    auto &s = *io->state;
    if (s.owned || s.generation == UINT64_MAX)
        return 1;
    bool retain_baseline = false;
    uint64_t baseline = 0;
    if (!io->reserve(io->ctx, profile, &retain_baseline, &baseline))
        return 1;
    s.owned = true;
    s.failed = s.paused = s.running = false;
    if (!retain_baseline)
        s.baseline_pages = baseline;
    ++s.generation;
    io->prepare_started(io->ctx);
    if (!syle_uefi_control_configure(io)) {
        s.failed = true;
        io->prepare_failed(io->ctx);
        return 1;
    }
    if (!io->activate(io->ctx)) {
        s.failed = true;
        return 1;
    }
    s.prepared = true;
    io->prepare_complete(io->ctx);
    return 0;
}

void syle_uefi_control_retire(syle_uefi_control_io *io) {
    auto &s = *io->state;
    s.owned = s.prepared = s.running = s.paused = false;
}
