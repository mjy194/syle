#ifndef SYLE_GUEST_APIC_H
#define SYLE_GUEST_APIC_H
#include "../../../hv/lapic.h"
#include "../../../hv/lapic_timer.h"
/* Opt-in single-BSP xAPIC/x2APIC register device profile. Not a complete Linux platform.
 * Guest exposure is caller-owned: do not advertise until CPUID, VM-exit/MSR
 * routing, firmware topology and event transactions are coherent.
 * No host MSR/APIC access. All functions are single-thread/serialized. */
struct guest_apic {
    struct lapic irq; /* priority core, internal x2APIC register encoding */
    bool x2apic;
    bool nmi_pending;
    uint32_t ldr, dfr;
    struct lapic_timer timer;
    uint32_t lvt[6]; /* CMCI, thermal, perf, LINT0, LINT1, error */
    uint32_t tmr[8];
    uint32_t pending_level[8];
    uint64_t icr;
};
static inline bool guest_apic_logical_target(uint32_t dfr,uint32_t ldr,unsigned destination){
    unsigned logical=ldr>>24;
    if(destination==255)return true;
    if(dfr==UINT32_MAX)return (logical&destination)!=0;
    return (logical>>4)==(destination>>4) && (logical&destination&15)!=0;
}
static inline bool guest_apic_target(unsigned sender,unsigned id,uint32_t dfr,uint32_t ldr,
                                     unsigned destination,uint32_t command) {
    switch ((command >> 18) & 3) {
    case 1: return id == sender;
    case 2: return true;
    case 3: return id != sender;
    default: return (command & 0x800) ? guest_apic_logical_target(dfr,ldr,destination)
                                      : destination == 255 || id == destination;
    }
}
/* The VM-entry event slot is shared with exceptions and ordinary IRQs. */
static inline bool guest_apic_nmi_ready(uint64_t blocking,uint64_t entry) {
    return !(blocking & ((1u<<0)|(1u<<1)|(1u<<3))) && !entry;
}
struct guest_apic_effect { bool eoi, level; uint8_t vector; };
#ifdef __cplusplus
extern "C" {
#endif
void guest_apic_init(struct guest_apic *, uint64_t now); /* explicit x2APIC */
void guest_apic_init_mode(struct guest_apic *,uint64_t now,bool x2apic);
/* xAPIC MMIO register offsets only; caller owns mapping and instruction decode.
 * Aligned 32-bit register access. Reject in x2APIC mode. */
bool guest_apic_mmio(struct guest_apic *,uint64_t offset,unsigned width,
                    bool write,uint32_t *value,uint64_t now,
                    struct guest_apic_effect *);
/* Invalid access atomically leaves model/output/effect unchanged. Successful
 * write resets effect, setting eoi only when an ISR vector was retired.
 * Route effect to IOAPIC after commit; never replay register write on callback
 * failure. Values are x2APIC MSRs; no MMIO/mode aliases are implied. */
bool guest_apic_read(struct guest_apic *, uint32_t msr,uint64_t now,uint64_t *);
bool guest_apic_write(struct guest_apic *,uint32_t msr,uint64_t value,
                       uint64_t now,struct guest_apic_effect *);
/* Fixed delivery; low vectors/disabled software APIC rejected without change.
 * Duplicate pending/in-service vector must use same trigger mode. IRR stores one event,
 * not a count. level pending and in-service trigger state are kept separately. */
bool guest_apic_enqueue(struct guest_apic *,unsigned vector,bool level);
bool guest_apic_select(const struct guest_apic *,uint8_t *);
bool guest_apic_accept(struct guest_apic *,uint8_t vector);
/* Poll timer into IRR; expiry consumed while software APIC disabled, no IRQ.
 * Invalid time/overflow leaves model unchanged. Coalesces multiple expiries. */
bool guest_apic_poll(struct guest_apic *,uint64_t now);
#ifdef __cplusplus
}
#endif
#endif
