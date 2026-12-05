extern "C" {
#include "../../include/syle/host_ap.h"
#include "../../include/syle/host_log.h"
}
#include "../../hvpp/hv/host_mp.h"
#include "../../hvpp/hv/host_pool.hpp"
#include "../../hv/mach_profile.h"

#include <cassert>
#include <cstdio>

struct host_ap {
        bool online;
};

namespace {
    unsigned ipis, bsp_flushes;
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

extern "C" void log_hex(uint64_t) {}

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

int main() {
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
        "host_mp: mailbox publication, controller quiescence, all-lane failure drainage, and root invalidation PASS");
}
