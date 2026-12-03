#ifndef SYLE_FIRMWARE_SMP_H
#define SYLE_FIRMWARE_SMP_H
#include "firmware_capacity.h"
#include <stdbool.h>
#include <stdint.h>
/* Per-VM scheduler cursors and virtual interrupt-routing state. Only the
 * coordinator mutates these fields, with remote execution quiescent. */
struct firmware_smp_state {
 /* Primary exit is published after its receipts settle; peer completion precedes dispatch. */
 uint64_t cycle_exit_reason;
 bool cycle_exit_pending;
 bool cycle_clock_burst;
 /* Per-cycle decisions, published only after the peer stage has joined. */
#if defined(SYLE_M2_RUNTIME_SMP) && defined(SYLE_M2_HOST_PARALLEL)
 bool cycle_parallel_l1,cycle_schedule_peers;
 bool cycle_run_peers_after_receipt;
#elif defined(SYLE_M2_HOST_PARALLEL)
 __uint128_t cycle_parallel_aps;
 bool cycle_run_peers_after_receipt;
#endif
 uint64_t timer_backlog[FW_CPU_CAPACITY];
 uint32_t icr_high,icr_low;
 unsigned svr_changes;
#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_HOST_PARALLEL)
 unsigned priority_slots;
 uint64_t priority_start;
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 unsigned ap_cursor;
 uint64_t scaled_ap_slots,idle_bsp_skips;
#endif
#if defined(SYLE_M2_RUNTIME_SMP) && defined(SYLE_M2_HOST_PARALLEL)
 unsigned host_cursor[1+HOST_AP_LIMIT];
 bool local_ap_turn;
#ifdef SYLE_M2_NESTED
 unsigned nested_bsp_turn;
#endif
#endif
 uint8_t elcr[2],shutdown_code,imcr_index,imcr;
 bool handoff;
};
#endif
