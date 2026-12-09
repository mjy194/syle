#ifndef SYLE_FIRMWARE_VCPU_H
#define SYLE_FIRMWARE_VCPU_H
#include "../../hvpp/hv/vmx/cpu_native.h"
#include "../../hvpp/vm/exit_dispatch.h"
#include "../firmware_cpu_mode.h"
#include "../firmware_platform_id.h"
#include "../../hvpp/vm/vcpu/guest_apic.h"
#include "../../hvpp/vm/vcpu/events.h"
#include "../../hvpp/hv/vmx/tpr_shadow.h"
#include "../firmware_halt.h"
#include "../firmware_pause.h"
#include "../firmware_timer_irq_session.h"
#include "../firmware_timer_irq_route.h"
#include "../firmware_irq_window.h"
#include "../linux_pic04_runtime.h"
#include "../firmware_clock_apic_transaction.h"
#include "../firmware_debug_read.h"
#include "../../hvpp/vm/vcpu/ext/debug.h"
#include "../../hvpp/vm/vcpu/state.h"
#include "../../hvpp/vm/vcpu/firmware_gp_history.h"
#include "../linux_microcode_model.h"
#include "../firmware_tpm_transaction.h"
#include "../../hvpp/vm/vcpu/ext/cache.h"
#include "../firmware_apic_accessed_transaction.h"
#include "../firmware_apic_svr_dirty_transaction.h"

/* One execution bank per guest CPU. The native entry ABI and its assembly
 * offsets remain internal to lvn_context. state holds the guest FX/MSR image
 * and host restoration scratch for the pinned execution interval.
 *
 * This object must stay resident and at a stable address while bound: callback
 * contexts refer to native. It cannot be copied, migrated or reset while an
 * entry is active or state.host_dirty is set. VMXON/VMCS ownership remains with
 * the pinned CPU session; VM teardown releases VMCSs before instance close. */
/* Legacy ExtINT delivery receipt and VMCS interrupt-window ownership.
 * The current platform routes the shared PIC to BSP only; APs must not take
 * over a reserved ticket. Clear only after this execution bank is detached. */
struct firmware_legacy_pic_execution {
    uint64_t irq5_receipts;
    struct lpr_runtime runtime;
    bool active, window;
    bool route_failed, route_busy;
};
struct firmware_vcpu_execution {
    struct lvn_context native;
    struct lvs_state state;
    struct lvs_ops state_ops;
    struct vm_exit_info exit;
    /* Guest control-register shadows; shared representation for BSP and AP. */
    struct cpu_control_state mode;
    /* Published only after this VMCS permits native paging operations. */
    bool native_paging;
    /* Programmable LAPIC bank, including pending NMI and timer state.
     * BSP firmware handoff imports into this same bank for every profile. */
    struct guest_apic lapic;
    struct vcpu_tpr_shadow tpr;
    /* Distinct debug contracts: fixed-read admission/poisoning and writable
     * boot-register state. Native guest DR6 remains in the entry ABI bank. */
    struct fdr_bank debug_read;
    struct fbd_bank debug;
    /* Legacy #GP injection and completion receipts belong to this VMCS.
     * The strict firmware adapter also stores its bounded RIP/CR3 history. */
    struct vcpu_gp_event gp;
    struct fbg_history gp_history;
    struct vcpu_debug_pf debug_pf;
    /* Virtual signature-refresh state, never the host microcode revision. */
    struct lmc_state microcode;
    struct fpid_state identity; /* Per-vCPU platform-ID instruction failure latch. */
    /* Instruction commit failure receipts, not TPM or physical cache state. */
    struct ftt_state tpm_absent;
    struct fwb_state cache;
    /* Legacy BSP one-attempt policy; AP maintenance uses per-call admission. */
    bool cache_attempted;
    struct vcpu_event_commit event_commit;
    /* Firmware timer handoff and delivery are bound to this vCPU/VMCS.
     * route.owner points into irq_session: never move a bound execution bank. */
    /* Pre-handoff firmware APIC/timer bank; distinct from the runtime LAPIC.
     * irq_route.source may reference its clock until the VM is torn down. */
    struct fct_state firmware_apic;
    /* Legacy one-shot firmware APIC access receipts, bound to this VMCS.
     * Plans borrow exit/memory views only during synchronous apply; consumed
     * plans must never be revalidated after return or rearmed before teardown.
     * These exact-instruction fixtures are not a general APIC MMIO model. */
    struct faat_state apic_accessed;
    struct fsdt_state apic_svr_dirty;
    struct ftis_session irq_session;
    struct ftirt_route irq_route;
    struct fiw_state irq_window;
    /* Consumed by reason-7 dispatch after fiw_after restored entry controls. */
    bool irq_window_rechecked;
    struct firmware_legacy_pic_execution legacy_pic;
    /* Instruction retirement/failure receipts belong to this VMCS lifetime.
     * Reset only after execution and VMCS teardown have completed. */
    struct fhl_state halt;
    struct fpa_state pause;
    uint64_t halt_eois, halt_last_eoi_wake;
};
/* Assembly binds the complete architectural state to the logical CPU. */
static inline bool firmware_vcpu_bind_state(struct firmware_vcpu_execution *vcpu){
 const struct cpu_state_binding state={&vcpu->native,&vcpu->debug,&vcpu->gp,&vcpu->debug_pf,&vcpu->event_commit};
 return syle_vcpu_bind_state(&vcpu->state,&state);
}
/* Local GP, debugger PF and LAPIC reservations share one VM-entry slot.
 * This checks software ownership, not VMCS fields or legacy PIC routing. */
static inline bool firmware_vcpu_local_events_valid(const struct firmware_vcpu_execution *vcpu){
 return cpu_local_events_valid(&vcpu->gp,&vcpu->debug_pf,&vcpu->event_commit);
}
/* PIC inflight alone may be an empty/deferred reservation. Only an armed
 * staged event consumes the entry slot; delivered/quarantined receipts must
 * be settled before another entry. Device-side ticket checks remain in PIC. */
static inline bool firmware_vcpu_entry_events_valid(const struct firmware_vcpu_execution *vcpu){
 if(!firmware_vcpu_local_events_valid(vcpu)||vcpu->legacy_pic.route_failed||vcpu->legacy_pic.route_busy)return false;
 const struct lpr_runtime *pic=&vcpu->legacy_pic.runtime;
 if(pic->failed||pic->busy||pic->irq.failed||pic->irq.busy)return false;
 const struct lei_irq *event=&pic->irq.event;
 if(event->phase==LEI_IDLE)return true;
 if(event->phase!=LEI_STAGED||!event->armed||event->cancellable||event->cleaned||
    !vcpu->legacy_pic.active||!pic->ready||!pic->inflight||!event->token||event->vector<32||
    event->token!=pic->irq.ticket.serial||event->vector!=pic->irq.ticket.vector)return false;
 return !vcpu->gp.pending&&!vcpu->debug_pf.pending&&!vcpu->event_commit.vector;
}
/* AP register-only bursts may not bypass a coordinator-owned entry receipt.
 * Legacy PIC receipts belong to BSP and are outside this AP admission check.
 * Pending arrivals in LAPIC IRR are not receipts; their polling policy remains
 * with the scheduler. Call only while the execution bank is exclusively owned. */
static inline bool firmware_vcpu_events_idle(const struct firmware_vcpu_execution *vcpu){
 return firmware_vcpu_local_events_valid(vcpu)&&!vcpu->gp.pending&&
        !vcpu->debug_pf.pending&&!vcpu->event_commit.vector;
}
#endif
