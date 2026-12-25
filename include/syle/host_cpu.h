#ifndef SYLE_HOST_CPU_H
#define SYLE_HOST_CPU_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Shared build capacity for registered host APs, excluding the BSP. */
#if defined(SYLE_HOST_CPU_COUNT)
#if SYLE_HOST_CPU_COUNT < 2 || SYLE_HOST_CPU_COUNT > 128
#error "SYLE_HOST_CPU_COUNT must include the BSP and 1 to 127 APs"
#endif
#define HOST_AP_LIMIT (SYLE_HOST_CPU_COUNT-1u)
#elif defined(SYLE_HOST_SMP)
#define HOST_AP_LIMIT 127u
#else
#define HOST_AP_LIMIT 3u
#endif

/* Kernel-owned recovery slot for the initialized current AP's native VMX/MSR
 * fixup path. Returns null when the current CPU has no registered AP tables.
 * Caller stays pinned to that CPU with interrupts disabled; only one native
 * operation may arm the slot at a time. The pointer is borrowed, must not be
 * freed, shared with another CPU, or used after CPU-context teardown.
 * This exposes neither AP startup/tables nor general exception recovery. */
volatile uint64_t *smp_cpu_vmx_fault_slot(void);
#ifdef __cplusplus
}
#endif
#endif
