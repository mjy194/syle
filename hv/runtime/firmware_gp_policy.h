#ifndef SYLE_FIRMWARE_GP_POLICY_H
#define SYLE_FIRMWARE_GP_POLICY_H
#include "../firmware_mmio_memory.h"
#include "../../hvpp/vm/vcpu/events.h"
#include "firmware_gp_history.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Restricted firmware policy, not the general #GP event interface. */
struct fbg_exit {uint64_t rip,rsp,idtr,idt_limit,gdtr,gdt_limit,flags;};
/* Only unsupported RDMSR CE. Caller authenticates actual CPL0 VM exit31,
 * length2, RCX, zero event metadata/vectoring/block/activity/pending debug,
 * disabled debug state and exclusive VMCS/owned RAM snapshot. Validates the
 * real instruction, IDT gate, GDT CS, executable handler and writable frame.
 * No RIP advancement: injects architectural #GP(0) for rdmsr_safe fixup. */
bool fbg_inject(struct vcpu_gp_event*,struct fbg_history*,const struct fmm_memory*,const struct fbg_exit*,void*,bool(*)(void*,uint32_t,uint64_t));
/* Requires actual host-restored exit after the pending injection. Timer/EPT
 * and ambiguous receipts stop, rather than clearing and retrying an event. */
bool fbg_after(struct vcpu_gp_event*,uint32_t reason,uint32_t vectoring,uint32_t interruption,void*,bool(*)(void*,uint32_t,uint64_t));
#ifdef __cplusplus
}
#endif
#endif
