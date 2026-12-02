#include "vmx_session.h"
unsigned syle_vmx_gate(const struct syle_vmx_caps *c, syle_u64 on, syle_u64 vmcs)
{
    unsigned size;
    syle_u64 cr4;
    if (!c->intel_vmx) return SYLE_NOT_INTEL_VMX;
    if (c->hypervisor) return SYLE_HYPERVISOR_PRESENT;
    if (!(c->feature & 1)) return SYLE_FEATURE_UNLOCKED;
    if (!(c->feature & 4)) return SYLE_FIRMWARE_DISABLED;
    size = (unsigned)((c->basic >> 32) & 0x1fff);
    if (!size || size > 4096 || (c->basic & (1ull << 31)) ||
        ((c->basic >> 50) & 15) != 6) return SYLE_BAD_BASIC;
    if (c->cr4 & SYLE_VMXE) return SYLE_ALREADY_OWNED;
    if ((c->cr0 & c->cr0_fixed0) != c->cr0_fixed0 || (c->cr0 & ~c->cr0_fixed1))
        return SYLE_CR0_INVALID;
    cr4 = c->cr4 | SYLE_VMXE;
    if ((cr4 & c->cr4_fixed0) != c->cr4_fixed0 || (cr4 & ~c->cr4_fixed1))
        return SYLE_CR4_INVALID;
    if (c->physical_bits < 32 || c->physical_bits > 52 || !on || !vmcs ||
        on == vmcs || ((on | vmcs) & 4095) ||
        ((on | vmcs) >> c->physical_bits) ||
        ((c->basic & (1ull << 48)) && ((on | vmcs) >> 32))) return SYLE_BAD_ADDRESS;
    return SYLE_OK;
}
void syle_vmx_cycle(const struct syle_vmx_caps *c, syle_u64 on, syle_u64 vmcs,
                    const struct syle_vmx_ops *ops, struct syle_vmx_result *r)
{
    syle_u64 active_vmcs = 0;
    unsigned status;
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
    ops->off(ops->ctx);
restore:
    ops->cr4(ops->ctx, c->cr4);
    if (status) { r->error = SYLE_INSTRUCTION_FAILED; r->instruction_status = status; }
}
