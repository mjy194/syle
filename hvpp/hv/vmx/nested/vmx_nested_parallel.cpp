#include "vmx_nested_parallel.hpp"

namespace syle::vmx {

    lvs_result run_parallel_l2_group(const vmx_nested_parallel_io &io) noexcept {
        if (!io.owner_of || !io.peer_eligible || !io.prepare_peer || !io.submit_ap || !io.run_bsp || !io.wait_ap ||
            !io.restore_peer || io.host_cpu_count == 0u || io.host_cpu_count > SYLE_VMX_PARALLEL_MAX_HOSTS ||
            io.local_owner >= io.host_cpu_count)
            return LVS_BAD_STATE;

        bool has_peer[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned vcpu_id[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        uint64_t previous_page[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned previous_resume[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        lvs_result result[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        bool valid_exit[SYLE_VMX_PARALLEL_MAX_HOSTS]{};

        has_peer[io.local_owner] = true;
        vcpu_id[io.local_owner] = io.local_vcpu_id;

        for (unsigned offset = 1u; io.pair && offset < io.vcpu_count; ++offset) {
            const unsigned id = (io.local_vcpu_id + offset) % io.vcpu_count;
            const unsigned owner = io.owner_of(io.ctx, id);
            if (owner >= io.host_cpu_count || has_peer[owner] || !io.peer_eligible(io.ctx, id))
                continue;
            if (!io.prepare_peer(io.ctx, owner, id, &previous_page[owner], &previous_resume[owner]))
                return LVS_BAD_STATE;
            has_peer[owner] = true;
            vcpu_id[owner] = id;
        }

        for (unsigned owner = 1u; owner < io.host_cpu_count; ++owner) {
            if (has_peer[owner])
                io.submit_ap(io.ctx, owner, vcpu_id[owner]);
        }

        if (has_peer[0])
            result[0] = io.run_bsp(io.ctx, vcpu_id[0], &valid_exit[0]);

        for (unsigned owner = 1u; owner < io.host_cpu_count; ++owner) {
            if (!has_peer[owner])
                continue;
            result[owner] = io.wait_ap(io.ctx, owner, &valid_exit[owner]);
        }

        uint64_t begin = 0, end = UINT64_MAX, max_skew = 0;
        uint64_t skews[SYLE_VMX_PARALLEL_MAX_HOSTS]{};
        unsigned entered = 0;

        for (unsigned owner = 0u; owner < io.host_cpu_count; ++owner) {
            if (!has_peer[owner])
                continue;
            if (valid_exit[owner] && io.account_overlap) {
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
                        if (!has_peer[earlier] || !valid_exit[earlier])
                            continue;
                        if (skew <= UINT64_MAX - skews[earlier])
                            io.record_pair_overlap(io.ctx, earlier, vcpu_id[earlier], owner, vcpu_id[owner],
                                                   skew + skews[earlier]);
                    }
                }
            }
            if (owner != io.local_owner)
                io.restore_peer(io.ctx, owner, vcpu_id[owner], previous_page[owner], previous_resume[owner],
                                result[owner]);
        }

        if (entered == io.host_cpu_count && end > begin && end - begin > 8192u &&
            (end - begin - 8192u) / 2u > max_skew && io.record_all_overlap)
            io.record_all_overlap(io.ctx);

        return result[io.local_owner];
    }

}  // namespace syle::vmx

extern "C" enum lvs_result vmx_nested_run_parallel_group(const struct vmx_nested_parallel_io *io) {
    return io ? syle::vmx::run_parallel_l2_group(*io) : LVS_BAD_STATE;
}
