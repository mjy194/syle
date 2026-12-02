#ifndef SYLE_HOST_AP_H
#define SYLE_HOST_AP_H
#include "host_smp_boot.h"

struct host_ap;
struct host_ap_fault { uint64_t vector, error, rip, cr2; };
/* One BSP-owned bootstrap group, before any AP starts. Contexts and entry
 * remain resident for the lifetime of the APs. Entry runs after private CPU
 * exception tables, CPU execution controls and physical LAPIC are initialized
 * and the APIC identity matches its launch record. IF=0; entry must not return.
 * Kernel owns the stacks, fault records and sealed trampoline. No release
 * or retry is supported yet; failure may retain a partially prepared group.
 * Output handles are published only on success. */
bool host_ap_prepare(const struct syle_boot_info *, const struct host_cpu_topology *,
    void (*entry)(void *), void *const *contexts, unsigned count,
    struct host_ap **out);
/* Serialized BSP start; never repeats INIT/SIPI for an attempted handle. */
enum host_ap_start_result host_ap_start(struct host_ap *, const struct host_apic *);
/* Borrowed stable stack top for a VMCS bound to this AP. No other CPU may
 * execute on it. Valid for the retained lifetime of the prepared handle. */
uint64_t host_ap_stack_top(const struct host_ap *);
bool host_ap_online(const struct host_ap *);
bool host_ap_read_fault(const struct host_ap *, struct host_ap_fault *);
/* AP-only, IF=0, after entry-local initialization. Publish once. */
void host_ap_publish_online(struct host_ap *);
/* AP-only, install once before enabling interrupts; handler owns EOI and
 * must use the kernel general-register-only/no-red-zone ABI and retain IF=0. */
void host_ap_set_ipi(void (*handler)(void *), void *context);
#endif
