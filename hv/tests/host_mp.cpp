extern "C" {
#include "../../include/syle/host_ap.h"
#include "../../include/syle/host_log.h"
}
#include "../../hvpp/hv/host/host_mp.h"
#include "../../hvpp/hv/host/host_pool.h"
#include "../../hvpp/vm/runtime_parallel.h"
#include "../core/firmware_ap.h"
#include "../../hv/mach_profile.h"

#include <cassert>
#include <cstdio>

struct host_ap {
        bool online;
};

namespace {
    unsigned ipis, bsp_flushes, log_count;
    uint64_t log_values[32];
    bool capture_log;
    uint32_t local_id = 7;
    bool refuse_ack;
    uint64_t current_root = 0x10001e;

    bool flush_bsp(void *, uint64_t eptp) {
        assert(eptp == current_root);
        ++bsp_flushes;
        return true;
    }
}  // namespace

extern "C" bool host_ap_read_fault(const host_ap *, host_ap_fault *) {
    return false;
}

extern "C" bool host_ap_online(const host_ap *ap) {
    return ap && ap->online;
}

extern "C" uint32_t host_apic_id(const host_apic *) {
    return local_id;
}

extern "C" void log_text(const char *) {}

extern "C" void log_hex(uint64_t v) { if (capture_log) log_values[log_count++] = v; }

extern "C" bool host_apic_send(const host_apic *, uint32_t target, uint32_t command) {
    auto &pool = syle::host_pool();
    assert(command == 0x40);
    for (auto &ap : pool.aps) {
        if (ap.ap_id != target)
            continue;
        const auto request = __atomic_load_n(&ap.request, __ATOMIC_ACQUIRE);
        assert(ap.done + 1 == request);
        assert(ap.op == FMP_SHOOTDOWN || ap.waking);
        if (ap.op == FMP_SHOOTDOWN)
            assert(ap.a == current_root);
        ++ipis;
        ++ap.host_ipis;
        ap.ok = !refuse_ack || target != 8;
        __atomic_store_n(&ap.done, request, __ATOMIC_RELEASE);
        return true;
    }
    assert(false);
    return false;
}

namespace {
    struct vmcs_reads {
        uint64_t reason{};
        unsigned calls{}, fail_at{};
    };
    bool read_vmcs(void *raw, uint32_t field, uint64_t *value) {
        auto &f = *static_cast<vmcs_reads *>(raw);
        if (++f.calls == f.fail_at)
            return false;
        *value = field == 0x4402 ? f.reason : field;
        return true;
    }

    void test_exit_snapshots() {
        uint64_t fields[SYLE_HMP_EXIT_FIELDS]{}, reason;
        unsigned cached = 99;
        vmcs_reads f{52, 0, 0};
        assert(syle_hmp_capture_exit(0x1000, 0x1000, false, &f, read_vmcs, &reason, fields, &cached));
        assert(!f.calls && !cached && reason == UINT64_MAX);
        assert(syle_hmp_capture_exit(0x1000, 0x1000, true, &f, read_vmcs, &reason, fields, &cached));
        assert(f.calls == 10 && cached == 10 && reason == 52);
        assert(!syle_hmp_cached_field(0x1000, 0x1000, fields, cached, 0x2400));
        assert(!syle_hmp_cached_field(0x1000, 0x2000, fields, cached, 0x681e));

        f = {48, 0, 5};
        assert(!syle_hmp_capture_exit(0x1000, 0x1000, true, &f, read_vmcs, &reason, fields, &cached));
        assert(f.calls == 5 && !cached);
        f = {48, 0, 0};
        assert(syle_hmp_capture_exit(0x1000, 0x1000, true, &f, read_vmcs, &reason, fields, &cached));
        assert(f.calls == SYLE_HMP_EXIT_FIELDS && cached == SYLE_HMP_EXIT_FIELDS);
        const auto *gpa = syle_hmp_cached_field(0x1000, 0x1000, fields, cached, 0x2400);
        assert(gpa && *gpa == 0x2400);
        f = {48, 0, 0};
        assert(syle_hmp_capture_exit(0x1000, 0x2000, true, &f, read_vmcs, &reason, fields, &cached));
        assert(f.calls == 1 && !cached && reason == 48);
    }

    struct group_test {
        unsigned stage, joined;
        bool fail_local, fail_first_remote, unsafe;
    };

    void test_group_drain() {
        group_test check{};
        const syle_hmp_group_ops ops{
            .ctx = &check,
            .submit = [](void *raw, unsigned owner, unsigned id, unsigned tag) {
                auto &f = *static_cast<group_test *>(raw);
                assert(f.stage++ + 1 == owner && id == 8 + owner && tag == owner + 3);
            },
            .local = [](void *raw, unsigned id, lvs_result *out, bool *valid) {
                auto &f = *static_cast<group_test *>(raw);
                assert(f.stage++ == 2 && id == 3);
                *out = LVS_EXIT;
                *valid = !f.fail_local;
                return !f.fail_local;
            },
            .join = [](void *raw, unsigned owner, lvs_result *out, bool *valid) {
                auto &f = *static_cast<group_test *>(raw);
                assert(f.stage++ == owner + 2 && ++f.joined == owner);
                *out = LVS_EXIT;
                *valid = owner == 2 || !f.fail_first_remote;
                return *valid;
            },
            .safe = [](void *raw) {
                auto &f = *static_cast<group_test *>(raw);
                assert(f.stage++ == 5 && f.joined == 2);
                return !f.unsafe;
            },
        };
        syle_hmp_job jobs[]{{true,false,3,0,LVS_BAD_STATE}, {true,false,9,4,LVS_BAD_STATE},
                            {true,false,10,5,LVS_BAD_STATE}};
        for (unsigned scenario = 0; scenario < 4; ++scenario) {
            check = {.stage = 0, .joined = 0, .fail_local = scenario == 1, .fail_first_remote = scenario == 2,
                     .unsafe = scenario == 3};
            assert(syle_hmp_run_group(jobs, 3, &ops) == (scenario == 0));
            assert(check.stage == 6 && jobs[2].valid_exit && jobs[2].result == LVS_EXIT);
        }
        check = {};
        jobs[2].vcpu = jobs[1].vcpu;
        assert(!syle_hmp_run_group(jobs, 3, &ops) && check.stage == 0);
        assert(!syle_hmp_run_group(jobs, SYLE_HMP_MAX_LANES + 1, &ops) && check.stage == 0);
    }
}

int main() {
    test_exit_snapshots();
    test_group_drain();
    const auto *profile = syle_mach_active_profile();
    assert(profile->host_parallel && profile->guest_smp && profile->runtime_smp);
    assert(!profile->win_guest_policy && !profile->warm_restart && !profile->full_pc_acpi);
    auto &pool = syle::host_pool();
    pool.count = 3;
    pool.bsp_id = local_id;
    pool.bsp.host.cpu.active = true;
    pool.bsp.ops.invept = flush_bsp;
    host_ap handles[]{{true}, {true}};
    for (unsigned i = 0; i < 2; ++i) {
        auto &ap = pool.aps[i];
        ap.id = i + 1;
        ap.ap_id = 8 + i;
        ap.cpu = &handles[i];
        ap.session.host.cpu.active = true;
    }
    lvn_context timing{};
    firmware_ap_cpu spans[2]{};
    timing.entry_tsc = 0;
    timing.exit_tsc = 20000;
    spans[0].execution.native.entry_tsc = 2000;
    spans[0].execution.native.exit_tsc = 17000;
    spans[1].execution.native.entry_tsc = 2000;
    spans[1].execution.native.exit_tsc = 18000;
    pool.aps[1].tsc_uncertainty = 8000;
    syle_rp_fixed_overlap(&timing, spans, 3, 7, true);
    assert(pool.aps[0].nested_pairs == 1 && pool.aps[0].overlap_ticks == 15000);
    assert(!pool.aps[1].nested_pairs && !pool.all_nested_overlaps);
    syle_rp_fixed_overlap(&timing, spans, 3, 3, false);
    assert(pool.aps[0].l1_pairs == 1 && !pool.all_l1_overlaps);
    pool.aps[1].tsc_uncertainty = 0;
    syle_rp_fixed_overlap(&timing, spans, 3, 7, false);
    assert(pool.aps[1].l1_pairs == 1 && pool.all_l1_overlaps == 1);
    pool.aps[0].entries = 31;
    pool.aps[0].host_ipis = 5;
    capture_log = true;
    fmp_report();
    capture_log = false;
    assert(log_count == 32 && log_values[0] == 31 && log_values[1] == 1 && log_values[2] == 2 &&
           log_values[3] == 1 && log_values[4] == 15000 && log_values[8] == 5 && log_values[11] == 1 &&
           log_values[17] == 2 && log_values[18] == 1 && log_values[27] == 1);
    assert(!pool.aps[0].entries && !pool.aps[0].l1_pairs && !pool.aps[0].nested_pairs &&
           !pool.aps[0].overlap_ticks && !pool.all_l1_overlaps && pool.aps[0].host_ipis == 5);
    pool.aps[0].host_ipis = 0;
    const unsigned ids[]{0, 2, 1};  // Physical lane and guest ID are independent.
    timing.entry_status = spans[1].execution.native.entry_status = 1;
    spans[0].execution.native.entry_status = 0;
    syle::vm_runtime::record_runtime_overlap(timing, spans, 3, ids, true);
    assert(pool.aps[0].l1_pairs == 1 && !pool.aps[1].l1_pairs && !pool.all_l1_overlaps);
    spans[0].execution.native.entry_status = 1;
    syle::vm_runtime::record_runtime_overlap(timing, spans, 3, ids, true);
    assert(pool.aps[0].l1_pairs == 2 && pool.aps[1].l1_pairs == 2 && pool.all_l1_overlaps == 1);
    const unsigned local_ap[]{1, 2, 0};  // Slot zero can run a guest AP, not the BSP.
    syle::vm_runtime::record_runtime_overlap(timing, spans, 3, local_ap, false);
    assert(pool.aps[0].l1_pairs == 3 && pool.aps[1].l1_pairs == 2 && pool.all_l1_overlaps == 1);
    assert(fmp_owner(4) == 1 && !fmp_call(0, FMP_TSC, 0, 0) && !fmp_call(3, FMP_TSC, 0, 0));
    assert(fmp_quiescent());
    pool.selected = 1;
    assert(!fmp_quiescent());
    pool.selected = 0;
    auto &first = pool.aps[0];
    fmp_submit(&first, FMP_READ, 0x681e, 0);
    assert(first.request == 1 && !fmp_idle(&first) && !ipis && !fmp_quiescent());
    assert(!fmp_invalidate_root(current_root) && !bsp_flushes);
    first.ok = true;
    __atomic_store_n(&first.done, first.request, __ATOMIC_RELEASE);
    assert(fmp_wait(&first) && fmp_quiescent());

    assert(fmp_invalidate_root(current_root) && bsp_flushes == 1 && ipis == 2);
    assert(first.shootdowns == 1 && pool.aps[1].shootdowns == 1);
    refuse_ack = true;
    assert(!fmp_invalidate_root(current_root) && bsp_flushes == 2 && ipis == 4);
    assert(fmp_idle(&first) && fmp_idle(&pool.aps[1]));
    assert(first.shootdowns == 1 && pool.aps[1].shootdowns == 2);
    first.session.host.cpu.active = false;
    assert(fmp_invalidate_root(current_root) && bsp_flushes == 3 && ipis == 5);
    assert(!fmp_wait_ticks());
    std::puts(
        "host_mp: mailbox publication, quiescence, root invalidation, exit snapshots, all-lane drainage and overlap/report reset PASS");
}
