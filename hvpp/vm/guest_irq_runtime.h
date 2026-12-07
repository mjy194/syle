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
struct fmm_memory;
struct syle_device_mov_exit;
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
uint64_t syle_girq_native_paging_controls(bool host_parallel);
bool syle_girq_lapic_time(uint64_t reference, uint64_t origin, uint64_t *now);
bool syle_girq_irq_mmio(bool vmcs_active, const struct fmm_memory *, const struct syle_device_mov_exit *,
                        uint64_t base, uint64_t g[15], uint64_t rflags, struct routed_ioapic_state *,
                        void *ctx, bool (*handoff)(void *),
                        bool (*lapic_reg)(void *, unsigned, bool, uint32_t *),
                        bool (*wr)(void *, uint32_t, uint64_t));

bool syle_girq_nested_lapic_register(bool handoff, unsigned id, unsigned cpu_count,
                                     unsigned off, bool write, uint32_t *value,
                                     struct guest_apic *apic, uint32_t *bsp_icr_low, uint32_t *bsp_icr_high,
                                     void *ctx,
                                     bool (*bsp_reg)(void *, unsigned, bool, uint32_t *),
                                     bool (*ap_reg)(void *, unsigned, unsigned, bool, uint32_t *),
                                     bool (*send_ipi)(void *, unsigned, uint32_t, uint32_t));
bool syle_girq_nested_cr8(bool irq_active, unsigned id, unsigned cpu_count,
                          bool write, uint64_t *value,
                          struct guest_apic *apic, volatile uint8_t *tpr_shadow,
                          void *ctx, void (*on_priority)(void *, const char *, uint8_t, uint8_t));
bool syle_girq_nested_has_event(bool irq_active, unsigned id, unsigned cpu_count,
                                struct guest_apic *apic);

struct syle_girq_handoff_ops {
    void *ctx;
    bool *active;
    bool *rtc_calendar_writable;
    bool *native_pause;
    bool host_parallel;
    bool msr_bitmap_enabled;
    bool host_pause_exit_cap;
    bool (*prepare_lapic)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    bool (*irq_wr)(void *ctx, uint32_t field, uint64_t value);
    bool (*bind_tpr)(void *ctx);
    bool (*bind_msr_lists)(void *ctx);
    bool (*enable_msr_bitmap)(void *ctx);
    bool (*allow_native_pause)(void *ctx);
    bool (*enable_paging)(void *ctx);
};
bool syle_girq_handoff(const struct syle_girq_handoff_ops *ops);

struct syle_diag_watch_view;
void syle_girq_watch_snapshot(const struct guest_apic *apic, uint8_t pic_irr, uint8_t pic_imr,
                              bool halted, bool pic_window, bool has_parked, bool parked,
                              bool has_nested, bool nested_halted, bool nested_if,
                              struct syle_diag_watch_view *out);

struct syle_girq_pci_pt_ops {
    void *ctx;
    bool interrupts_active;
    unsigned cpu_count;
    bool has_smp_aps;
    struct guest_apic *bsp_apic;
    bool (*take_irq)(uint8_t *vec, uint8_t *dest);
    void (*on_bsp_msi)(void *ctx, const char *src, uint8_t vec, uint8_t dest);
    struct guest_apic *(*ap_apic)(void *ctx, unsigned dest);
    void (*mark_ap_runnable)(void *ctx, unsigned dest);
};
void syle_girq_deliver_pci_pt(const struct syle_girq_pci_pt_ops *ops);
#ifdef __cplusplus
}
#endif
#endif
