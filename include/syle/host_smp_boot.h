#ifndef SYLE_HOST_SMP_BOOT_H
#define SYLE_HOST_SMP_BOOT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot.h"
#include "host_cpu.h"

/* Physical host APIC access, never a guest device model. Caller admits the
 * CPU/APIC mode first and supplies an already mapped UC xAPIC register page.
 * x2APIC calls require supported/enabled MSRs; these are not fault probes.
 * Local operations run on their target CPU with IF=0. Serialize ICR writes
 * on each sending CPU. A successful send is not an AP-online acknowledgement.
 * No allocation, mapping, ownership transfer or CPU shutdown is performed. */
struct host_apic { volatile uint32_t *registers; bool x2apic; };
uint64_t host_apic_base(void);
uint32_t host_apic_boot_id(bool x2apic);
uint32_t host_apic_id(const struct host_apic *);
void host_apic_eoi(const struct host_apic *);
void host_apic_init_local(const struct host_apic *);
bool host_apic_send(const struct host_apic *, uint32_t target, uint32_t command);

/* Serialized BSP bootstrap only. Delay retains the existing 8254 tick units
 * (1,193,182 Hz), calibrated TSC preference and bounded PIT polling fallback.
 * It may reprogram PIT channel 2; not a general scheduler/clock service. */
bool host_smp_boot_delay(unsigned ticks);
/* Validated, resident boot metadata and descriptor array supplied by caller.
 * Read-only copying within an admitted single descriptor/direct-map range.
 * The trampoline check proves boot-map ownership, not mapping/executable state. */
bool host_smp_boot_read(void *boot, uint64_t physical, void *destination, size_t bytes);
bool host_smp_trampoline_owned(const struct syle_boot_info *);

struct host_cpu_topology {
    uint64_t lapic_base;
    uint32_t bsp_id, ap_ids[HOST_AP_LIMIT];
    unsigned enabled_count;
    bool x2apic;
};
enum host_topology_result { HOST_TOPOLOGY_OK, HOST_TOPOLOGY_APIC_MODE, HOST_TOPOLOGY_ACPI };
/* BSP-only, after APIC feature admission. Validates firmware topology against
 * the current hardware APIC base and BSP identity, without starting any CPU.
 * enabled_count may exceed storage capacity; only the first HOST_AP_LIMIT AP
 * IDs are retained. Output is unchanged on failure. Boot tables remain stable
 * throughout the call; no firmware pointers escape into the result. */
enum host_topology_result host_smp_discover(const struct syle_boot_info *,
    struct host_cpu_topology *);

enum host_ap_start_result {
    HOST_AP_STARTED, HOST_AP_START_INVALID, HOST_AP_START_SEND,
    HOST_AP_START_WAIT
};
/* BSP-only, serialized startup of a fresh AP. Trampoline is a prepared,
 * mapped 4K SIPI page below 1 MiB; AP entry publishes online with release
 * semantics after local initialization, or publishes fault_valid on failure.
 * Both words remain resident and start at zero. Failure after sending INIT
 * does not prove the AP stopped: retain its page, stack and context, and do
 * not retry startup or reuse these resources without a shutdown protocol.
 * STARTED acknowledges initialization only, not VMX enablement. */
enum host_ap_start_result host_smp_start_ap(const struct host_apic *,
    uint32_t target, uint64_t trampoline, const unsigned *online,
    const uint32_t *fault_valid);
#endif
