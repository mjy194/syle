#include "../common/vmx_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct fake {
    unsigned calls, fail_at, off_count, writes, active, fail_off;
    syle_u64 cr4;
    int mismatch;
    syle_u64 expected_on_pa, expected_vmcs_pa;
    int pages_freed;
};
static void cr4(void *ctx, syle_u64 v) { struct fake *f = ctx; assert(!f->active); f->writes++; f->cr4 = v; }
static unsigned instruction(struct fake *f) { return ++f->calls == f->fail_at ? 2 : 0; }
static unsigned on(void *ctx, syle_u64 pa)
{
    struct fake *f = ctx; unsigned ret;
    assert(pa == (f->expected_on_pa ? f->expected_on_pa : 0x1000) && (f->cr4 & SYLE_VMXE));
    ret = instruction(f); if (!ret) f->active = 1; return ret;
}
static unsigned clear(void *ctx, syle_u64 pa)
{
    struct fake *f = ctx;
    assert(f->active && pa == (f->expected_vmcs_pa ? f->expected_vmcs_pa : 0x2000));
    return instruction(f);
}
static unsigned load(void *ctx, syle_u64 pa) { return clear(ctx, pa); }
static unsigned read_current(void *ctx, syle_u64 *pa)
{
    struct fake *f = ctx; assert(f->active);
    *pa = f->mismatch ? 0xdead000 : (f->expected_vmcs_pa ? f->expected_vmcs_pa : 0x2000);
    return instruction(f);
}
static unsigned off(void *ctx)
{
    struct fake *f = ctx;
    assert(f->active && (f->cr4 & SYLE_VMXE));
    f->off_count++;
    if (f->fail_off) return f->fail_off;
    f->active = 0;
    return 0;
}
static struct syle_vmx_caps valid(void)
{
    struct syle_vmx_caps c = {0};
    c.intel_vmx = 1; c.feature = 5; c.physical_bits = 48;
    c.basic = 42 | (4096ull << 32) | (6ull << 50);
    c.cr0 = 0x80000021; c.cr4 = 0x620;
    c.cr0_fixed0 = 0x80000021; c.cr0_fixed1 = ~0ull;
    c.cr4_fixed0 = SYLE_VMXE; c.cr4_fixed1 = ~0ull;
    return c;
}
static struct syle_vmx_result cycle_at(struct syle_vmx_caps c, syle_u64 on_pa, syle_u64 vmcs_pa, struct fake *f)
{
    struct syle_vmx_result r = {0};
    struct syle_vmx_ops ops = {f, cr4, on, clear, load, read_current, off};
    f->expected_on_pa = on_pa;
    f->expected_vmcs_pa = vmcs_pa;
    syle_vmx_cycle(&c, on_pa, vmcs_pa, &ops, &r);
    if (r.error == SYLE_QUARANTINED) {
        assert(f->active);
        assert(f->writes == 1 && (f->cr4 & SYLE_VMXE));
        /* Caller must retain VMXON/VMCS pages on quarantine, never free them. */
        f->pages_freed = 0;
    } else {
        assert(!f->active);
        if (f->writes) assert(f->writes == 2 && f->cr4 == c.cr4);
        f->pages_freed = 1;
    }
    assert(r.abi == SYLE_HOST_ABI);
    return r;
}
static struct syle_vmx_result cycle(struct syle_vmx_caps c, struct fake *f)
{
    return cycle_at(c, 0x1000, 0x2000, f);
}
static void rejected(struct syle_vmx_caps c, unsigned error)
{
    struct fake f = {0};
    struct syle_vmx_result r = cycle(c, &f);
    assert(r.error == error && r.step == SYLE_STEP_GATE);
    assert(!f.calls && !f.writes && !f.off_count);
}
int main(void)
{
    struct syle_vmx_caps c = valid();
    struct syle_vmx_result r;
    unsigned i;
    for (i = 0; i < 1000; i++) {
        struct fake f = {0}; r = cycle(c, &f);
        assert(!r.error && r.step == SYLE_STEP_DONE && f.off_count == 1 && f.calls == 5 && f.pages_freed);
    }
    for (i = 1; i <= 5; i++) {
        struct fake f = {0}; f.fail_at = i; r = cycle(c, &f);
        assert(r.error == SYLE_INSTRUCTION_FAILED && r.instruction_status == 2);
        assert(r.step == i + 1 && f.calls == i && f.off_count == (i != 1) && f.pages_freed);
    }
    { struct fake f = {0}; f.mismatch = 1; r = cycle(c, &f);
      assert(r.error == SYLE_CURRENT_MISMATCH && f.off_count == 1 && f.pages_freed); }

    /* VMXOFF failure must quarantine: keep VMX active, skip CR4 restore, retain pages. */
    {
        struct fake f = {0};
        f.fail_off = 1;
        r = cycle(c, &f);
        assert(r.error == SYLE_QUARANTINED && r.step == SYLE_STEP_DONE);
        assert(r.instruction_status == 1 && f.off_count == 1 && f.active && !f.pages_freed);
    }
    {
        struct fake f = {0};
        f.fail_at = 3;
        f.fail_off = 2;
        r = cycle(c, &f);
        assert(r.error == SYLE_QUARANTINED && r.step == SYLE_STEP_LOAD);
        assert(r.instruction_status == 2 && f.off_count == 1 && f.active && !f.pages_freed);
    }

    /* allow_nested gating: default rejects hypervisor, SYLE_VMX_GATE_ALLOW_NESTED admits it. */
    c.intel_vmx = 0; rejected(c, SYLE_NOT_INTEL_VMX); c = valid();
    c.hypervisor = 1; rejected(c, SYLE_HYPERVISOR_PRESENT);
    c.flags = SYLE_VMX_GATE_ALLOW_NESTED;
    {
        struct fake f = {0};
        r = cycle(c, &f);
        assert(!r.error && r.step == SYLE_STEP_DONE && f.off_count == 1 && f.calls == 5);
    }
    c = valid();

    c.feature = 0; rejected(c, SYLE_FEATURE_UNLOCKED); c = valid();
    c.feature = 1; rejected(c, SYLE_FIRMWARE_DISABLED); c = valid();
    c.cr4 |= SYLE_VMXE; rejected(c, SYLE_ALREADY_OWNED); c = valid();
    c.cr0 = 0; rejected(c, SYLE_CR0_INVALID); c = valid();
    c.cr4_fixed1 &= ~SYLE_VMXE; rejected(c, SYLE_CR4_INVALID); c = valid();
    c.basic |= 1ull << 31; rejected(c, SYLE_BAD_BASIC); c = valid();
    c.basic &= ~(15ull << 50); rejected(c, SYLE_BAD_BASIC); c = valid();

    /* IA32_VMX_BASIC[48] controls 32-bit vs 64-bit physical address validation. */
    assert(!syle_vmx_requires_32bit_phys(c.basic));
    assert(syle_vmx_gate(&c, 0x1000, 0x1000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 0x1001, 0x2000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 1ull << 48, 0x2000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 1ull << 33, 1ull << 34) == SYLE_OK);
    {
        struct fake f = {0};
        r = cycle_at(c, 1ull << 33, 1ull << 34, &f);
        assert(!r.error && r.step == SYLE_STEP_DONE && f.calls == 5 && f.off_count == 1);
    }
    c.basic |= SYLE_VMX_BASIC_32BIT_ADDR;
    assert(syle_vmx_requires_32bit_phys(c.basic));
    assert(syle_vmx_gate(&c, 1ull << 32, 0x2000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 0x1000, 1ull << 32) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 0xfffff000ull, 0xffffe000ull) == SYLE_OK);

    assert(SYLE_HOST_UAPI_VERSION == 1u && SYLE_HOST_OP_CYCLE == 0x80u);
    assert((SYLE_HOST_CAP_VMX_CYCLE & SYLE_HOST_CAP_ALLOW_NESTED) == 0u);
    assert((SYLE_HOST_CAP_PCI_INVENTORY & SYLE_HOST_CAP_ALLOW_NESTED) == 0u);
    assert(sizeof(struct syle_vmx_result) == 32);
    puts("VMX lifecycle: admission, nested gate, quarantine, BASIC[48], cleanup and 1000 cycles PASS");
}
