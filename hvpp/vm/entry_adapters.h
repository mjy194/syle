#ifndef SYLE_VM_ENTRY_ADAPTERS_H
#define SYLE_VM_ENTRY_ADAPTERS_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vcpu_execution;
struct firmware_interrupt_runtime;
struct guest_apic;
struct lvn_context;
typedef bool (*syle_entry_read)(void *, uint32_t, uint64_t *);
typedef bool (*syle_entry_write)(void *, uint32_t, uint64_t);
struct syle_ap_event_ops {
    syle_entry_read read;
    syle_entry_write write;
    bool (*failure)(const char *, bool);
    bool (*lapic_before)(unsigned, unsigned *);
    bool (*debug_control)(struct firmware_vcpu_execution *);
};
bool syle_ap_msr_gp(struct firmware_vcpu_execution *, bool, const struct syle_ap_event_ops *);
bool syle_ap_gp_receipt(struct firmware_vcpu_execution *, unsigned, uint64_t, const struct syle_ap_event_ops *);
bool syle_ap_prepare_event(struct firmware_vcpu_execution *, unsigned, bool, unsigned *, const struct syle_ap_event_ops *);
struct syle_l2_event_ops {
    void (*pmu)(struct lvn_context *, struct guest_apic *);
    bool (*poll)(unsigned, uint64_t *);
};
int syle_l2_interrupt(struct guest_apic *, struct lvn_context *, unsigned, const struct syle_l2_event_ops *,
                      uint32_t, uint64_t, uint64_t, uint64_t *, bool *, bool *);
bool syle_l2_stage(struct guest_apic *, struct firmware_interrupt_runtime *, unsigned, uint64_t, syle_entry_write);
#ifdef __cplusplus
}
#endif
#endif
