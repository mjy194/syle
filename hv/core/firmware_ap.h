#ifndef SYLE_FIRMWARE_AP_H
#define SYLE_FIRMWARE_AP_H
#include "firmware_vcpu.h"
#include "../../hvpp/vm/vcpu/ext/debug.h"
#include "../../hvpp/vm/vcpu/ext/cache.h"
#include "../firmware_timer_100m_mmio.h"
#ifdef SYLE_M2_WINDOWS
#include "../firmware_windows_msr.h"
struct win_tsc_binding {uint32_t sequence;uint64_t adjustment;};
#endif
#if defined(SYLE_M2_DUAL_VCPU) && defined(SYLE_M2_HOST_PARALLEL)
#define FMP_EXIT_SNAPSHOT
#define FMP_EXIT_FIELD_COUNT 26u
#endif
/* Per-VM AP state, stable while native callbacks and VMCS ownership are bound.
 * Retain every page until its owner has acknowledged detach and invalidation. */
struct firmware_ap_cpu {
 uint64_t page,last_reason,last_qual,last_rip,entries,starts;
 const char *failure_step;
 bool failure_current_exit;
#ifdef SYLE_M2_WINDOWS
 struct win_cpu_msrs win_msrs;
 struct win_tsc_binding win_tsc;
 uint64_t tsc_adjustment,spin_rip,spin_retry;
 bool pm1_read_seen;
#endif
 struct ft100_mmio timer;
 uint64_t last_operand;
 uint32_t mmio_value;
#ifdef SYLE_M2_RUNTIME_SMP
 uint64_t pause_until;
 uint32_t tsc_sequence;
#endif
#ifdef FMP_EXIT_SNAPSHOT
 uint64_t exit_fields[FMP_EXIT_FIELD_COUNT];
 unsigned exit_cached;
#endif
 bool initialized,runnable,halt_if;
 struct firmware_vcpu_execution execution;
};
#endif
