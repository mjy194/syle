#ifndef SYLE_FIRMWARE_AP_H
#define SYLE_FIRMWARE_AP_H
#include "firmware_vcpu.h"
#include "../../hvpp/vm/vcpu/ext/debug.h"
#include "../../hvpp/vm/vcpu/ext/cache.h"
#include "../firmware_timer_100m_mmio.h"

#include "../firmware_windows_msr.h"
struct win_tsc_binding {uint32_t sequence;uint64_t adjustment;};
#if defined(SYLE_GUEST_SMP) && defined(SYLE_HOST_PARALLEL)
#define FMP_EXIT_SNAPSHOT
#endif
#define FMP_EXIT_FIELD_COUNT 26u
/* Per-VM AP state, stable while native callbacks and VMCS ownership are bound.
 * Layout is shared by the C firmware and the C++ VM across all profiles.
 * Retain every page until its owner has acknowledged detach and invalidation. */
struct firmware_ap_cpu {
 uint64_t page,last_reason,last_qual,last_rip,entries,starts;
 const char *failure_step;
 bool failure_current_exit;
 struct win_cpu_msrs win_msrs;
 struct win_tsc_binding win_tsc;
 uint64_t tsc_adjustment,spin_rip,spin_retry;
 bool pm1_read_seen;
 struct ft100_mmio timer;
 uint64_t last_operand;
 uint32_t mmio_value;
 uint64_t pause_until;
 uint32_t tsc_sequence;
 uint64_t exit_fields[FMP_EXIT_FIELD_COUNT];
 unsigned exit_cached;
 bool initialized,runnable,halt_if;
 struct firmware_vcpu_execution execution;
};
#endif
