#include "../include/syle/host_ap.h"
#include "../include/syle/host_memory.h"
#include "smp_cpu.h"
#include "host_ap_native.h"

struct host_ap {
    unsigned slot, online;
    uint32_t apic_id;
    bool attempted;
    uint64_t trampoline;
    struct smp_cpu_fault fault;
    struct host_apic apic;
    void (*entry)(void *);
    void *context;
    _Alignas(16) unsigned char stack[32768];
};
static struct host_ap aps[HOST_AP_LIMIT];
static bool claimed;

static __attribute__((noreturn)) void ap_entry(void *context) {
    struct host_ap *ap = context;
    smp_cpu_init_at(ap->slot, &ap->fault);
    host_ap_prepare_local_cpu();
    host_apic_init_local(&ap->apic);
    if (host_apic_id(&ap->apic) != ap->apic_id) host_ap_halt();
    ap->entry(ap->context);
    host_ap_halt();
}
uint64_t host_ap_stack_top(const struct host_ap *ap) {
    return (uintptr_t)(ap->stack + sizeof ap->stack);
}
bool host_ap_prepare(const struct syle_boot_info *boot,
    const struct host_cpu_topology *top, void (*entry)(void *),
    void *const *contexts, unsigned count, struct host_ap **out) {
    if (claimed || !boot || !top || !entry || !contexts || !out ||
        !count || count > HOST_AP_LIMIT || count >= top->enabled_count ||
        !host_smp_trampoline_owned(boot)) return false;
    claimed = true;
    struct smp_cpu_boot launch[HOST_AP_LIMIT];
    for (unsigned i = 0; i < count; i++) {
        struct host_ap *ap = &aps[i];
        ap->slot = i;
        ap->apic_id = top->ap_ids[i];
        ap->trampoline = boot->ap_trampoline.base;
        ap->apic = (struct host_apic){
            .registers = (volatile uint32_t *)(uintptr_t)top->lapic_base,
            .x2apic = top->x2apic
        };
        ap->entry = entry;
        ap->context = contexts[i];
        launch[i] = (struct smp_cpu_boot){ap->apic_id, host_ap_stack_top(ap), ap};
    }
    const uint64_t low = boot->ap_trampoline.base;
    if (!smp_bootstrap_prepare_many(paging_phys_to_virt(low), low, paging_root(),
        ap_entry, launch, count) || !paging_smp_prepare(low, top->lapic_base))
        return false;
    for (unsigned i = 0; i < count; i++) out[i] = &aps[i];
    return true;
}
enum host_ap_start_result host_ap_start(struct host_ap *ap, const struct host_apic *apic) {
    if (!ap || ap->attempted) return HOST_AP_START_INVALID;
    ap->attempted = true;
    paging_note_ap_start();
    return host_smp_start_ap(apic, ap->apic_id, ap->trampoline,
        &ap->online, &ap->fault.valid);
}
bool host_ap_online(const struct host_ap *ap) {
    return __atomic_load_n(&ap->online, __ATOMIC_ACQUIRE) != 0;
}
void host_ap_publish_online(struct host_ap *ap) {
    __atomic_store_n(&ap->online, 1, __ATOMIC_RELEASE);
}
bool host_ap_read_fault(const struct host_ap *ap, struct host_ap_fault *out) {
    if (!__atomic_load_n(&ap->fault.valid, __ATOMIC_ACQUIRE)) return false;
    *out = (struct host_ap_fault){ap->fault.vector, ap->fault.error,
        ap->fault.rip, ap->fault.cr2};
    return true;
}
void host_ap_set_ipi(void (*handler)(void *), void *context) {
    smp_cpu_set_ipi(handler, context);
}
