#include "vmx_session.h"
unsigned syle_vmx_gate(const struct syle_vmx_caps *c, syle_u64 on, syle_u64 vmcs)
{
    unsigned err = syle_vmx_gate_caps(c);
    if (err) return err;
    return syle_vmx_gate_addrs(c, on, vmcs);
}
void syle_vmx_cycle(const struct syle_vmx_caps *c, syle_u64 on, syle_u64 vmcs,
                    const struct syle_vmx_ops *ops, struct syle_vmx_result *r)
{
    syle_u64 active_vmcs = 0;
    unsigned status, off_status;
    r->abi = SYLE_HOST_ABI;
    r->basic = c->basic;
    r->step = SYLE_STEP_GATE;
    r->instruction_status = 0;
    r->error = syle_vmx_gate(c, on, vmcs);
    if (r->error) return;
    ops->cr4(ops->ctx, c->cr4 | SYLE_VMXE);
    r->step = SYLE_STEP_VMXON;
    status = ops->on(ops->ctx, on);
    if (status) goto restore;
    r->step = SYLE_STEP_CLEAR;
    status = ops->clear(ops->ctx, vmcs);
    if (status) goto off;
    r->step = SYLE_STEP_LOAD;
    status = ops->load(ops->ctx, vmcs);
    if (status) goto off;
    r->step = SYLE_STEP_VERIFY;
    status = ops->read_current(ops->ctx, &active_vmcs);
    if (status) goto off;
    if (active_vmcs != vmcs) { r->error = SYLE_CURRENT_MISMATCH; goto off; }
    r->step = SYLE_STEP_RELEASE;
    status = ops->clear(ops->ctx, vmcs);
    if (!status) r->step = SYLE_STEP_DONE;
off:
    off_status = ops->off(ops->ctx);
    if (off_status) {
        /* VMXOFF failed: do not clear CR4.VMXE or release VMX pages. */
        r->error = SYLE_QUARANTINED;
        r->instruction_status = off_status;
        return;
    }
restore:
    ops->cr4(ops->ctx, c->cr4);
    if (status) { r->error = SYLE_INSTRUCTION_FAILED; r->instruction_status = status; }
}
