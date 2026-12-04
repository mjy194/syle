#ifndef SYLE_BOOT_L1_LATENCY_MONITOR_H
#define SYLE_BOOT_L1_LATENCY_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tagged userspace benchmark window (100 ns reference clock). */
#define SYLE_L1_LATENCY_CPUID UINT32_C(0x4f53594c)

struct l1_latency {
    uint64_t begin, end, last_slot_end, wait, wait_max, slots, pauses;
    uint64_t irq_pending, poll_delay_max, inject_delay_max, irqs, last_irq;
    uint64_t timer_periodic, timer_oneshot;
    uint64_t blocked_age, blocked_rip, blocked_exit, blocked_operand, blocked_gate;
    bool active, runnable;
};

struct syle_l1_latency_cpuid_regs {
    uint32_t a, b, c, d;
};

void syle_l1_latency_slot(struct l1_latency *t, bool entering, bool runnable, uint64_t now);
bool syle_l1_latency_cpuid(struct l1_latency *t, unsigned id, uint32_t leaf, uint32_t sub, bool handoff_ready,
                           uint64_t sample_tsc, struct syle_l1_latency_cpuid_regs *out);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_BOOT_L1_LATENCY_MONITOR_H */
