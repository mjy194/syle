#include "../../include/syle/host_ap.h"
#include "../smp_cpu.h"
#include "../host_ap_native.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned mode, prep_calls, map_calls, start_calls, noted, initialized;
static unsigned stage;
static struct smp_cpu_boot records[HOST_AP_LIMIT];
static void (*native_entry)(void *);
static struct smp_cpu_fault *fault_slot;
static unsigned char page[4096];
static jmp_buf returned;
static struct host_ap *handles[2];
static unsigned context[2] = {7, 9};
static bool owned = true;
static void (*ipi)(void *);
static void *ipi_ctx;
bool host_smp_trampoline_owned(const struct syle_boot_info *boot) {
    assert(boot->ap_trampoline.base == 0x8000); return owned;
}
void *paging_phys_to_virt(uint64_t pa) { assert(pa == 0x8000); return page; }
uint64_t paging_root(void) { return 0x100000; }
int paging_smp_prepare(uint64_t low, uint64_t lapic) {
    assert(prep_calls == 1 && low == 0x8000 && lapic == 0xfee00000);
    map_calls++; return mode != 2;
}
void paging_note_ap_start(void) { noted++; }
bool smp_bootstrap_prepare_many(void *p, uint64_t low, uint64_t root,
    void (*entry)(void *), const struct smp_cpu_boot *cpus, unsigned count) {
    assert(p == page && low == 0x8000 && root == 0x100000 && count == 2);
    prep_calls++;
    native_entry = entry;
    memcpy(records, cpus, count * sizeof(*cpus));
    assert(records[0].apic_id == 42 && records[1].apic_id == 43);
    assert(records[0].stack_top != records[1].stack_top);
    assert(!(records[0].stack_top & 15) && !(records[1].stack_top & 15));
    return mode != 1;
}
void smp_cpu_init_at(unsigned slot, struct smp_cpu_fault *fault) {
    assert(slot == initialized && !fault->valid);
    initialized++; fault_slot = fault;
    stage = 1;
}
void host_ap_prepare_local_cpu(void) { assert(stage == 1); stage = 2; }
void host_apic_init_local(const struct host_apic *apic) {
    assert(stage == 2 && apic->x2apic == (mode == 5));
    assert((uintptr_t)apic->registers == 0xfee00000);
    stage = 3;
}
uint32_t host_apic_id(const struct host_apic *apic) {
    assert(stage == 3 && apic->x2apic == (mode == 5)); stage = 4;
    return mode == 3 ? 0xffff : 41 + initialized;
}
__attribute__((noreturn)) void host_ap_halt(void) { longjmp(returned, 2); }
void smp_cpu_set_ipi(void (*fn)(void *), void *ctx) { ipi = fn; ipi_ctx = ctx; }
enum host_ap_start_result host_smp_start_ap(const struct host_apic *apic,
    uint32_t target, uint64_t low, const unsigned *online, const uint32_t *fault) {
    assert(apic && low == 0x8000 && target == 42 + start_calls);
    assert(!*online && !*fault && noted == start_calls + 1);
    start_calls++;
    return start_calls == 1 ? HOST_AP_START_SEND : HOST_AP_STARTED;
}
static void guest_worker(void *ctx) {
    unsigned i = initialized - 1;
    assert(stage == 4 && ctx == &context[i]);
    stage = 5;
    if (mode == 4) return;
    host_ap_publish_online(handles[i]);
    longjmp(returned, 1);
}
int main(int argc, char **argv) {
    assert(argc == 2); mode = (unsigned)atoi(argv[1]);
    struct syle_boot_info boot = {0}; boot.ap_trampoline.base = 0x8000;
    struct host_cpu_topology top = {.enabled_count=3, .lapic_base=0xfee00000,
        .ap_ids={42,43}};
    top.x2apic = mode == 5;
    void *contexts[] = {&context[0], &context[1]};
    assert(!host_ap_prepare(NULL, &top, guest_worker, contexts, 2, handles));
    assert(!host_ap_prepare(&boot, &top, guest_worker, contexts, 0, handles));
    assert(!host_ap_prepare(&boot, &top, guest_worker, contexts, 3, handles));
    owned = false;
    assert(!host_ap_prepare(&boot, &top, guest_worker, contexts, 2, handles));
    owned = true;
    assert(!prep_calls && !map_calls && !noted);
    bool ok = host_ap_prepare(&boot, &top, guest_worker, contexts, 2, handles);
    assert(ok == (mode != 1 && mode != 2));
    assert(!host_ap_prepare(&boot, &top, guest_worker, contexts, 2, handles));
    assert(prep_calls == 1 && map_calls == (mode == 1 ? 0u : 1u));
    if (!ok) {
        assert(!handles[0] && !handles[1] && !start_calls && !noted);
        puts("host AP preparation failure retained PASS"); return 0;
    }
    assert(handles[0] != handles[1]);
    assert(host_ap_stack_top(handles[0]) == records[0].stack_top);
    assert(host_ap_stack_top(handles[1]) == records[1].stack_top);
    struct host_apic apic = {.x2apic=true};
    assert(host_ap_start(handles[0], &apic) == HOST_AP_START_SEND);
    assert(host_ap_start(handles[0], &apic) == HOST_AP_START_INVALID);
    assert(host_ap_start(handles[1], &apic) == HOST_AP_STARTED);
    assert(host_ap_start(handles[1], &apic) == HOST_AP_START_INVALID);
    assert(start_calls == 2 && noted == 2);
    for (unsigned i = 0; i < 2; i++) {
        assert(!host_ap_online(handles[i]));
        struct host_ap_fault out, before;
        memset(&out, 0xa5, sizeof out); before = out;
        assert(!host_ap_read_fault(handles[i], &out));
        assert(!memcmp(&out, &before, sizeof out));
        int receipt = setjmp(returned);
        if (!receipt) native_entry(records[i].context);
        if (mode == 3 || mode == 4) {
            assert(receipt == 2 && !host_ap_online(handles[i]));
            assert(stage == (mode == 3 ? 4u : 5u));
            puts("host AP identity/returned entry halts without online publication PASS");
            return 0;
        }
        assert(receipt == 1 && stage == 5);
        assert(host_ap_online(handles[i]));
        fault_slot->vector = 13; fault_slot->error = 7;
        fault_slot->rip = 0x1234; fault_slot->cr2 = 0x5678;
        __atomic_store_n(&fault_slot->valid, 1, __ATOMIC_RELEASE);
        assert(host_ap_read_fault(handles[i], &out));
        assert(out.vector == 13 && out.error == 7 && out.rip == 0x1234 && out.cr2 == 0x5678);
    }
    host_ap_set_ipi(guest_worker, &context[0]);
    assert(ipi == guest_worker && ipi_ctx == &context[0]);
    puts("host AP owned stacks, entry, fault publication and startup retention PASS");
}
