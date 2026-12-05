#ifndef SYLE_FIRMWARE_CPU_H
#define SYLE_FIRMWARE_CPU_H
#include "../linux_vcpu_backend.h"
/* Native control registers saved before this CPU enables VMXE. These belong
 * to the physical CPU session, not to any VM being prepared or destroyed.
 * BSP uses all fields for its restore guard; AP currently uses cr4 only. */
struct firmware_cpu_control {
    uint64_t cr0, cr3, cr4;
    bool vmxe_changed;
};

/* One pinned host CPU's execution session. The operations borrow backend's
 * address, so never copy or relocate a bound session. Failed teardown retains
 * all members until that CPU completes close. host still combines its CPU
 * VMXON resource with a primary VMCS. The instance retains VMXON across VM
 * destruction; VMCS detach/rebind and final CPU close run on this owner. */
struct firmware_cpu_session {
    struct firmware_cpu_control control;
    struct lvb_context backend;
    struct lvh_ops ops;
    struct lvh_context host;
};
/* Forget a fully closed session only, on its pinned CPU with callbacks and
 * entry excluded. Failure leaves every ownership token intact. The caller
 * must separately prove native host-state restoration and VM teardown;
 * zero page counts alone are not an execution-quiescence certificate. */
static inline bool firmware_cpu_reset_closed(struct firmware_cpu_session *s){
    if(!s||s->control.vmxe_changed||s->backend.active||s->backend.root||
       s->backend.current||!vmx_active_vmcs_empty(&s->backend.active_vmcs)||
       s->host.cpu.active||s->host.cpu.page||s->host.vmcs.page||
       s->host.ready||s->host.quarantined)return false;
#ifdef __cplusplus
    *s=firmware_cpu_session{};
#else
    *s=(struct firmware_cpu_session){0};
#endif
    return true;
}
#endif
