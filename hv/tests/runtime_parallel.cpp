#include "../../hvpp/vm/runtime_parallel.hpp"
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
bool syle_ap_discard_backoff(unsigned) { return false; }
bool syle_ap_is_suspended(unsigned) { return false; }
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
bool syle_ap_sync_group_clock() { return true; }
bool syle_ap_group_host_safe() { note(safe); return true; }
void syle_ap_group_host_failed() { note(fail); fatal = true; }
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
    std::puts("Runtime AP group: production lane join, settle-all barrier, failed receipts and nested/normal exclusivity PASS");
}
