#ifndef SYLE_VM_GUEST_IRQ_RUNTIME_H
#define SYLE_VM_GUEST_IRQ_RUNTIME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "devices/ioapic_state.h"
#include "vcpu/events.h"
#include "vcpu/guest_apic.h"
struct vm_device_state;
struct syle_girq_before_ops {
 void *ctx; struct guest_apic *bsp_apic; struct vcpu_event_commit *bsp_commit; uint64_t *staged_counter; bool *pmi_flag;
 void (*deliver_pci_pt)(void *);
 void (*on_pmu_queue)(void *, uint8_t);
 bool (*poll_ps2)(void *);
 struct vm_device_state *devices;
 bool (*irq_line)(struct ioapic *, unsigned, bool);
 bool (*sample_bsp_timer)(uint64_t *);
 void (*on_timer_queue)(void *, uint8_t);
 bool (*update_tpr_threshold)(void *);
 bool (*vmread)(void *, uint32_t, uint64_t *);
 bool (*vmwrite)(void *, uint32_t, uint64_t);
 void (*on_staged)(void *, uint8_t);
};
uint64_t syle_girq_primary_controls(uint64_t, uint64_t, uint64_t, bool, bool, bool, bool, bool);
bool syle_girq_sync_paging(uint64_t *, uint64_t *, bool, void *, bool (*)(void *, uint32_t, uint64_t *), bool (*)(void *, uint64_t));
bool syle_girq_tsc_update(uint32_t *, uint64_t *, uint64_t, bool, bool, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, bool, void *, bool (*)(void *, uint32_t, uint64_t *), bool (*)(void *, uint32_t, uint64_t));
void syle_girq_tpr_readback(struct guest_apic *, const volatile uint8_t *, const char *, void *, void (*)(void *, const char *, uint8_t, uint8_t));
bool syle_girq_tpr_threshold(const struct guest_apic *, const volatile uint8_t *, uint8_t *, bool, void *, bool (*)(void *, uint32_t, uint64_t));
bool syle_girq_ioapic_enqueue(struct routed_ioapic_state *, uint8_t, unsigned, bool, void *, struct guest_apic *(*)(void *, unsigned), void (*)(void *, uint8_t, unsigned));
bool syle_girq_ioapic_register(struct routed_ioapic_state *, unsigned, bool, uint32_t *);
bool syle_girq_bsp_lapic_register(struct guest_apic *, struct routed_ioapic_state *, volatile uint8_t *, uint64_t *, uint64_t, unsigned, bool, uint32_t *, void *, void (*)(void *, uint8_t), void (*)(void *, const char *, uint8_t, uint8_t));
void syle_girq_pmu_interrupt(bool *, struct guest_apic *, bool, void *, void (*)(void *, uint8_t));
bool syle_girq_nmi_before(struct vcpu_event_commit *, struct guest_apic *, unsigned *, void *, bool (*)(void *, uint32_t, uint64_t *), bool (*)(void *, uint32_t, uint64_t));
bool syle_girq_before(const struct syle_girq_before_ops *, unsigned *);
#ifdef __cplusplus
}
#endif
#endif
