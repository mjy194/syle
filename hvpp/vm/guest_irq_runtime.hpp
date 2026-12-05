#ifndef SYLE_VM_GUEST_IRQ_RUNTIME_HPP
#define SYLE_VM_GUEST_IRQ_RUNTIME_HPP
#include "guest_irq_runtime.h"
namespace syle::vm_runtime {
uint64_t girq_primary_controls(uint64_t planned, uint64_t cp, uint64_t npc, bool msr, bool np, bool tsc, bool pause, bool tpr) noexcept;
bool girq_sync_paging(uint64_t *cr3, uint64_t &cr4, bool sc, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*ok)(void *, uint64_t)) noexcept;
bool girq_tsc_update(uint32_t &bseq, uint64_t &badj, uint64_t adj, bool el, bool act, uint64_t cp, uint64_t cs, uint64_t mult, uint64_t off, uint64_t orig, uint32_t vseq, bool sok, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t)) noexcept;
void girq_tpr_readback(guest_apic &a, const volatile uint8_t *sh, const char *src, void *ctx, void (*cb)(void *, const char *, uint8_t, uint8_t)) noexcept;
bool girq_tpr_threshold(const guest_apic &a, const volatile uint8_t *val, uint8_t &thr, bool smp, void *ctx, bool (*wr)(void *, uint32_t, uint64_t)) noexcept;
bool girq_ioapic_enqueue(routed_ioapic_state &r, uint8_t vec, unsigned ncpu, bool smp, void *ctx, guest_apic *(*get)(void *, unsigned), void (*on_bsp)(void *, uint8_t, unsigned)) noexcept;
bool girq_ioapic_register(routed_ioapic_state &r, unsigned off, bool wr, uint32_t &val) noexcept;
bool girq_bsp_lapic_register(guest_apic &a, routed_ioapic_state &r, volatile uint8_t *tpr, uint64_t &eois, uint64_t now, unsigned off, bool wr, uint32_t &val, void *ctx, void (*on_tmr)(void *, uint8_t), void (*on_pri)(void *, const char *, uint8_t, uint8_t)) noexcept;
void girq_pmu_interrupt(bool &pmi, guest_apic &a, bool is_bsp, void *ctx, void (*on_pmu)(void *, uint8_t)) noexcept;
bool girq_nmi_before(struct vcpu_event_commit &c, guest_apic &a, unsigned &inj, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t)) noexcept;
bool girq_before(const syle_girq_before_ops &ops, unsigned &inj) noexcept;
}
#endif
