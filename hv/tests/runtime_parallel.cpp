#include "../../hvpp/vm/runtime_parallel.hpp"
#include "../../hvpp/hv/host_pool.h"
#include "../core/firmware_host_pool.h"
#ifdef SYLE_NESTED_VMX
#include "../../hvpp/hv/vmx/nested/vmx_nested_context.h"
#endif
extern "C" {
#include "../core/firmware_vm.h"
#include "../core/firmware_ap.h"
}
#include <cassert>
#include <cstdio>

namespace {
    firmware_vm vm{};
    firmware_ap_cpu aps[3]{};
    enum phase { prime, submit, enter, join, safe, settle, publish, nested, fail };
    struct mark { phase type; unsigned id; };
    mark trace[32]{};
    unsigned pos{}, fault{};
    bool fatal{};

    void note(phase type, unsigned id = 0) { trace[pos++] = {type, id}; }
    void expect(unsigned i, phase type, unsigned id = 0) {
        assert(i < pos && trace[i].type == type && trace[i].id == id);
    }
    void reset(unsigned reason = 0) {
        vm.aps = aps;
        vm.smp = {};
        for (auto &ap : aps) {
            ap = {};
            ap.runnable = true;
            ap.last_reason = 40;
        }
        vm.bsp.firmware_apic.reference = 1;
        pos = 0;
        fatal = false;
        fault = reason;
    }
}
extern "C" {
void __wrap_syle_hmp_submit_entry(unsigned lane, unsigned id, unsigned tag) {
    assert(lane == 1 && id == 1 && tag == 1);
    note(submit, id);
}
bool __wrap_syle_hmp_wait_entry(unsigned lane, lvs_result *out, bool *valid) {
    assert(lane == 1);
    note(join, lane);
    *out = LVS_EXIT;
    *valid = true;
    return fault != 2;
}
bool syle_ap_resume_suspended(unsigned id, bool *keep) {
    if (fault == 3 && id == 2) {
        *keep = false;
        note(nested, id);
    }
    return true;
}
bool syle_ap_sample_lapic(unsigned) { assert(false); return false; }
bool guest_apic_select(const guest_apic *, uint8_t *) { assert(false); return false; }
void syle_ap_trace_group_slot(unsigned, bool, bool, uint64_t) { assert(false); }
bool syle_ap_reference_sample(uint64_t *) { assert(false); return false; }
bool syle_vm_clock_sync() { return true; }
bool syle_vm_host_safe() { note(safe); return true; }
void syle_vm_host_fatal() { note(fail); fatal = true; }
bool syle_ap_prime_lane(unsigned lane, unsigned id, unsigned *vector) {
    assert((lane == 0 && id == 2) || (lane == 1 && id == 1));
    note(prime, id);
    *vector = 32 + id;
    return true;
}
lvs_result syle_ap_enter_group_bsp() { note(enter, 0); return LVS_EXIT; }
bool syle_ap_enter_lane_zero(unsigned id, lvs_result *out) {
    assert(id == 2);
    note(enter, id);
    *out = LVS_EXIT;
    return true;
}
bool syle_ap_settle_lane(unsigned id, lvs_result out, unsigned vector) {
    assert(out == LVS_EXIT && vector == 32 + id);
    note(settle, id);
    return fault != 1 || id != 1;
}
bool syle_ap_publish_lane(unsigned id) { note(publish, id); return true; }
}
int main() {
    reset();
    assert(syle_vm_run_ap_group(&vm, 2, 4, false, nullptr) && pos == 10);
    expect(0, prime, 2); expect(1, prime, 1);
    expect(2, submit, 1); expect(3, enter, 2); expect(4, join, 1); expect(5, safe);
    expect(6, settle, 2); expect(7, settle, 1);
    expect(8, publish, 2); expect(9, publish, 1);

    reset(1);
    assert(!syle_vm_run_ap_group(&vm, 2, 4, false, nullptr) && pos == 8 && !fatal);
    expect(4, join, 1); expect(6, settle, 2); expect(7, settle, 1);

    reset(2);
    assert(!syle_vm_run_ap_group(&vm, 2, 4, false, nullptr) && pos == 7 && fatal);
    expect(4, join, 1); expect(5, safe); expect(6, fail);

    reset(3);
    assert(syle_vm_run_ap_group(&vm, 2, 4, false, nullptr) && pos == 7);
    expect(0, nested, 2); expect(1, prime, 1); expect(4, safe);
    expect(5, settle, 1); expect(6, publish, 1);

    reset();
    lvs_result bsp = LVS_BAD_STATE;
    assert(syle_vm_run_ap_group(&vm, 2, 4, false, &bsp) && bsp == LVS_EXIT && pos == 7);
    expect(0, prime, 1); expect(2, enter, 0); expect(3, join, 1);
    expect(5, settle, 1); expect(6, publish, 1);
    {
        /* syle_rp_switch_vmcs: nested L2 lane routing + cache clear, L1 AP bounds/page check. */
        struct sw_mock {
            unsigned clears{0}, switches{0}, last_id{0};
            bool last_nested{false};
        } sm{};
        syle_rp_switch_ops so{};
        so.ctx = &sm; so.nested_enabled = true; so.nested_page = 0x9000u; so.nested_id = 2u;
        so.host_selected = 2u; so.selected_ap = 1u; so.cpu_count = 4u;
        so.ap_page_at = [](void *, unsigned id) -> uint64_t { return 0x1000u * id; };
        so.clear_exit_cached = [](void *c, unsigned) { ++static_cast<sw_mock *>(c)->clears; };
        so.switch_lane = [](void *c, unsigned id, uint64_t, uint64_t, bool n) -> bool {
            auto &m = *static_cast<sw_mock *>(c); ++m.switches; m.last_id = id; m.last_nested = n; return true;
        };
        /* Missing clear_exit_cached for nested_id > 0 fails closed before switch_lane. */
        {
            auto bad = so; bad.clear_exit_cached = nullptr;
            assert(!syle_rp_switch_vmcs(0x2000u, 0x9000u, &bad) && sm.switches == 0u);
        }
        /* Valid nested switch clears exit cache and passes nested=true. */
        assert(syle_rp_switch_vmcs(0x2000u, 0x9000u, &so) && sm.clears == 1u && sm.switches == 1u && sm.last_id == 2u && sm.last_nested);
        /* Nested mismatch on host_selected rejects without clearing cache. */
        so.host_selected = 1u;
        assert(!syle_rp_switch_vmcs(0x2000u, 0x9000u, &so) && sm.clears == 1u && sm.switches == 1u);
        /* L1 AP switch entering AP 1 (host_selected=0, to=0x1000). */
        so.host_selected = 0u; so.selected_ap = 1u;
        assert(syle_rp_switch_vmcs(0x500u, 0x1000u, &so) && sm.switches == 2u && sm.last_id == 1u && !sm.last_nested);
        /* L1 AP switch returning from AP 2 (host_selected=2, from=0x2000). */
        so.host_selected = 2u;
        assert(syle_rp_switch_vmcs(0x2000u, 0x500u, &so) && sm.switches == 3u && sm.last_id == 2u && !sm.last_nested);
        /* Wrong page rejects. */
        assert(!syle_rp_switch_vmcs(0x3000u, 0x500u, &so) && sm.switches == 3u);
        /* Out-of-range nested_id (>= cpu_count) fails closed before clear_exit_cached or switch_lane. */
        {
            auto oob = so; oob.nested_id = 4u; oob.host_selected = 4u;
            unsigned before_c = sm.clears, before_s = sm.switches;
            assert(!syle_rp_switch_vmcs(0x2000u, 0x9000u, &oob) && sm.clears == before_c && sm.switches == before_s);
        }
        /* Valid BSP nested_id == 0 succeeds without requiring clear_exit_cached. */
        {
            auto bsp = so; bsp.nested_id = 0u; bsp.host_selected = 0u; bsp.clear_exit_cached = nullptr;
            unsigned before_c = sm.clears, before_s = sm.switches;
            assert(syle_rp_switch_vmcs(0x500u, 0x9000u, &bsp) && sm.clears == before_c &&
                   sm.switches == before_s + 1u && sm.last_id == 0u && sm.last_nested);
        }
        /* Disabled nested falls through to normal L1 routing without dereferencing nested fields. */
        {
            auto dis = so; dis.nested_enabled = false; dis.nested_page = 0u; dis.host_selected = 0u; dis.selected_ap = 1u;
            assert(syle_rp_switch_vmcs(0x500u, 0x1000u, &dis) && sm.last_id == 1u && !sm.last_nested);
        }
    }
    {
        auto &pool = *syle_hv_host_pool();
        const unsigned saved_count = pool.count, saved_selected = pool.selected;
        pool.count = 0; pool.selected = 3;
        assert(syle_hv_selected_lane() == 0u);
        pool.count = 2; pool.selected = 3;
        assert(syle_hv_selected_lane() == 1u);
        pool.selected = 2;
        assert(syle_hv_selected_lane() == 0u);
        pool.count = saved_count; pool.selected = saved_selected;
        const uint8_t saved_shift = pool.bsp.host.caps.timer_shift;
        pool.bsp.host.caps.timer_shift = 7u;
        assert(syle_hv_timer_shift() == 7u);
        pool.bsp.host.caps.timer_shift = saved_shift;
    }
#ifdef SYLE_NESTED_VMX
    {
        nested_l1_context nested_slots[3]{};
        firmware_ap_cpu nested_aps[2]{};
        nested_aps[0].runnable = true; nested_aps[0].last_reason = 1;
        nested_aps[1].runnable = true; nested_aps[1].last_reason = 1;
        firmware_vm nvm{};
        nvm.aps = nested_aps;
        nvm.nested = nested_slots;
        nvm.nested_enabled = true;
        /* AP 1 has pause_backoff=1: decremented to 0 and skipped this round (not entered). */
        nested_slots[1].pause_backoff = 1;
        /* AP 2 becomes suspended after first iteration: removed from continuation batch. */
        nested_slots[2].entry.suspended = true;
        pos = 0; fatal = false; fault = 0;
        assert(syle_vm_run_ap_group(&nvm, 2, 3, false, nullptr));
        assert(nested_slots[1].pause_backoff == 0);
        unsigned ap1_enters = 0, ap2_enters = 0;
        for (unsigned i = 0; i < pos; ++i) {
            if (trace[i].type == enter && trace[i].id == 1) ++ap1_enters;
            if (trace[i].type == enter && trace[i].id == 2) ++ap2_enters;
        }
        assert(ap1_enters == 0 && ap2_enters == 1);
    }
#endif
    std::puts("Runtime AP group: production lane join, settle-all barrier, failed receipts and nested/normal exclusivity PASS");
}
