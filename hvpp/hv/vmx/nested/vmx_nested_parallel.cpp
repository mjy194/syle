#include "vmx_nested_parallel.h"
#include "../../host/host_pool.h"

namespace syle::vmx {

    lvs_result run_parallel_l2_group(const vmx_nested_parallel_io &io, const syle_hmp_group_ops &group) noexcept {
        if (!io.peer_eligible || !io.prepare_peer || !io.restore_peer ||
            !group.submit || !group.local || !group.join || !io.host_cpu_count ||
            io.host_cpu_count > SYLE_VMX_PARALLEL_MAX_HOSTS || !io.vcpu_count || io.local_vcpu_id >= io.vcpu_count)
            return LVS_BAD_STATE;
        const unsigned local_owner = syle::lane_owner(io.local_vcpu_id, io.host_cpu_count);

        bool has_peer[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned vcpu_id[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        uint64_t previous_page[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned previous_resume[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        syle_hmp_job jobs[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        static_assert(SYLE_VMX_PARALLEL_MAX_HOSTS <= SYLE_HMP_MAX_LANES);

        has_peer[local_owner] = true;
        vcpu_id[local_owner] = io.local_vcpu_id;

        for (unsigned offset = 1u; io.pair && offset < io.vcpu_count; ++offset) {
            const unsigned id = (io.local_vcpu_id + offset) % io.vcpu_count;
            const unsigned owner = syle::lane_owner(id, io.host_cpu_count);
            if (owner >= io.host_cpu_count || has_peer[owner] || !io.peer_eligible(io.ctx, id))
                continue;
            if (!io.prepare_peer(io.ctx, owner, id, &previous_page[owner], &previous_resume[owner]))
                return LVS_BAD_STATE;
            has_peer[owner] = true;
            vcpu_id[owner] = id;
        }

        for (unsigned owner = 0; owner < io.host_cpu_count; ++owner) {
            jobs[owner].active = has_peer[owner];
            jobs[owner].vcpu = vcpu_id[owner];
        }
        if (!syle::hv_runtime::run_group(jobs, io.host_cpu_count, group))
            return LVS_BAD_STATE;

        uint64_t begin = 0, end = UINT64_MAX, max_skew = 0;
        uint64_t skews[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned entered = 0;

        for (unsigned owner = 0u; owner < io.host_cpu_count; ++owner) {
            if (!has_peer[owner])
                continue;
            if (jobs[owner].valid_exit && io.account_overlap) {
                uint64_t entry_tsc = 0, exit_tsc = 0, skew = 0;
                io.account_overlap(io.ctx, owner, vcpu_id[owner], true, &entry_tsc, &exit_tsc, &skew);
                skews[owner] = skew;
                if (skew > max_skew)
                    max_skew = skew;
                if (entry_tsc > begin)
                    begin = entry_tsc;
                if (exit_tsc < end)
                    end = exit_tsc;
                ++entered;
                if (io.record_pair_overlap) {
                    for (unsigned earlier = 0u; earlier < owner; ++earlier) {
                        if (!has_peer[earlier] || !jobs[earlier].valid_exit)
                            continue;
                        if (skew <= UINT64_MAX - skews[earlier])
                            io.record_pair_overlap(io.ctx, earlier, vcpu_id[earlier], owner, vcpu_id[owner],
                                                   skew + skews[earlier]);
                    }
                }
            }
            if (owner != local_owner)
                io.restore_peer(io.ctx, owner, vcpu_id[owner], previous_page[owner], previous_resume[owner],
                                jobs[owner].result);
        }

        if (entered == io.host_cpu_count && end > begin && end - begin > 8192u &&
            (end - begin - 8192u) / 2u > max_skew && io.record_all_overlap)
            io.record_all_overlap(io.ctx);

        return jobs[local_owner].result;
    }

}  // namespace syle::vmx

extern "C" enum lvs_result vmx_nested_run_parallel_group(const struct vmx_nested_parallel_io *io) {
#ifdef SYLE_HOST_PARALLEL
    if (!io || !io->run_bsp || !io->fatal)
        return LVS_BAD_STATE;
    const syle_hmp_group_ops group{
        .ctx = &io,
        .submit = [](void *, unsigned owner, unsigned id, unsigned) { syle_hmp_submit_entry(owner, id, 1); },
        .local = [](void *raw, unsigned id, lvs_result *out, bool *valid) {
            const auto &r = **static_cast<const vmx_nested_parallel_io **>(raw);
            *out = r.run_bsp(r.ctx, id, valid);
            return true;
        },
        .join = [](void *raw, unsigned owner, lvs_result *out, bool *valid) {
            if (syle_hmp_wait_entry(owner, out, valid))
                return true;
            (**static_cast<const vmx_nested_parallel_io **>(raw)).fatal();
            return false;
        },
        .safe = nullptr,
    };
    return syle::vmx::run_parallel_l2_group(*io, group);
#else
    (void)io;
    return LVS_BAD_STATE;
#endif
}

namespace syle::vmx {
lvs_result run_fixed_l2_group(const vmx_nested_fixed_group_io &io) noexcept {
    if (!io.run_solo || !io.fatal)
        return LVS_BAD_STATE;
    if (!io.pair || io.host_cpu_count < io.vcpu_count)
        return io.run_solo(io.ctx, io.owner);
    if (io.vcpu_count == 0u || io.vcpu_count > SYLE_VMX_PARALLEL_MAX_HOSTS ||
        io.owner >= io.vcpu_count || !io.prepare_peer || !io.run_group || !io.restore_peer) {
        io.fatal();
        return LVS_BAD_STATE;
    }
    bool run[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
    uint32_t saved_resume[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
    lvs_result outcomes[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
    bool valid_exits[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
    run[io.owner] = true;
    for (unsigned id = 0; id < io.vcpu_count; ++id) {
        if (id == io.owner)
            continue;
        if (io.peer_eligible && !io.peer_eligible(io.ctx, id))
            continue;
        if (!io.prepare_peer(io.ctx, id, &saved_resume[id])) {
            io.fatal();
            return LVS_BAD_STATE;
        }
        run[id] = true;
    }
    if (!io.run_group(io.ctx, run, io.vcpu_count, outcomes, valid_exits)) {
        io.fatal();
        return LVS_BAD_STATE;
    }
    uint64_t entered = 0;
    for (unsigned id = 0; id < io.vcpu_count; ++id) {
        if (run[id] && valid_exits[id])
            entered |= (UINT64_C(1) << id);
    }
    if (valid_exits[0] && io.record_overlap)
        io.record_overlap(io.ctx, entered | UINT64_C(1));
    for (unsigned id = 0; id < io.vcpu_count; ++id) {
        if (!run[id] || id == io.owner)
            continue;
        if (!io.restore_peer(io.ctx, id, saved_resume[id], outcomes[id])) {
            io.fatal();
            return LVS_BAD_STATE;
        }
    }
    return outcomes[io.owner];
}
}  // namespace syle::vmx

extern "C" enum lvs_result vmx_nested_run_fixed_group(const struct vmx_nested_fixed_group_io *io) {
    return io ? syle::vmx::run_fixed_l2_group(*io) : LVS_BAD_STATE;
}
