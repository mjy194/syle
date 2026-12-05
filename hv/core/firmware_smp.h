#ifndef SYLE_FIRMWARE_SMP_H
#define SYLE_FIRMWARE_SMP_H
#include "../../include/syle/guest_control.h"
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
 bool cycle_parallel_l1,cycle_schedule_peers,cycle_run_peers_after_receipt;
 __uint128_t cycle_parallel_aps;
 /* Store coordinator receipts uniformly, bounded by the public CPU limit. */
 uint64_t timer_backlog[SYLE_GUEST_MAX_VCPUS];
 uint32_t icr_high,icr_low;
 unsigned svr_changes;
 unsigned priority_slots;
 uint64_t priority_start;
 unsigned ap_cursor;
 uint64_t scaled_ap_slots,idle_bsp_skips;
 unsigned host_cursor[SYLE_GUEST_MAX_VCPUS];
 bool local_ap_turn;
 unsigned nested_bsp_turn;
 uint8_t elcr[2],shutdown_code,imcr_index,imcr;
 bool handoff;
};
#endif
