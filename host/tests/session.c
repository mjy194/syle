#include "../common/vmx_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct fake {
    unsigned calls, fail_at, off_count, writes, active;
    syle_u64 cr4;
    int mismatch;
};
static void cr4(void *ctx, syle_u64 v) { struct fake *f = ctx; assert(!f->active); f->writes++; f->cr4 = v; }
static unsigned instruction(struct fake *f) { return ++f->calls == f->fail_at ? 2 : 0; }
static unsigned on(void *ctx, syle_u64 pa)
{
    struct fake *f = ctx; unsigned ret;
    assert(pa == 0x1000 && (f->cr4 & SYLE_VMXE));
    ret = instruction(f); if (!ret) f->active = 1; return ret;
}
static unsigned clear(void *ctx, syle_u64 pa)
{
    struct fake *f = ctx; assert(f->active && pa == 0x2000); return instruction(f);
}
static unsigned load(void *ctx, syle_u64 pa) { return clear(ctx, pa); }
static unsigned read_current(void *ctx, syle_u64 *pa)
{
    struct fake *f = ctx; assert(f->active);
    *pa = f->mismatch ? 0xdead000 : 0x2000; return instruction(f);
}
static void off(void *ctx)
{
    struct fake *f = ctx; assert(f->active && (f->cr4 & SYLE_VMXE)); f->active = 0; f->off_count++;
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
static struct syle_vmx_result cycle(struct syle_vmx_caps c, struct fake *f)
{
    struct syle_vmx_result r = {0};
    struct syle_vmx_ops ops = {f, cr4, on, clear, load, read_current, off};
    syle_vmx_cycle(&c, 0x1000, 0x2000, &ops, &r);
    assert(!f->active);
    if (f->writes) assert(f->writes == 2 && f->cr4 == c.cr4);
    assert(r.abi == SYLE_HOST_ABI);
    return r;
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
        assert(!r.error && r.step == SYLE_STEP_DONE && f.off_count == 1 && f.calls == 5);
    }
    for (i = 1; i <= 5; i++) {
        struct fake f = {0}; f.fail_at = i; r = cycle(c, &f);
        assert(r.error == SYLE_INSTRUCTION_FAILED && r.instruction_status == 2);
        assert(r.step == i + 1 && f.calls == i && f.off_count == (i != 1));
    }
    { struct fake f = {0}; f.mismatch = 1; r = cycle(c, &f);
      assert(r.error == SYLE_CURRENT_MISMATCH && f.off_count == 1); }
    c.intel_vmx = 0; rejected(c, SYLE_NOT_INTEL_VMX); c = valid();
    c.hypervisor = 1; rejected(c, SYLE_HYPERVISOR_PRESENT); c = valid();
    c.feature = 0; rejected(c, SYLE_FEATURE_UNLOCKED); c = valid();
    c.feature = 1; rejected(c, SYLE_FIRMWARE_DISABLED); c = valid();
    c.cr4 |= SYLE_VMXE; rejected(c, SYLE_ALREADY_OWNED); c = valid();
    c.cr0 = 0; rejected(c, SYLE_CR0_INVALID); c = valid();
    c.cr4_fixed1 &= ~SYLE_VMXE; rejected(c, SYLE_CR4_INVALID); c = valid();
    c.basic |= 1ull << 31; rejected(c, SYLE_BAD_BASIC); c = valid();
    c.basic &= ~(15ull << 50); rejected(c, SYLE_BAD_BASIC); c = valid();
    assert(syle_vmx_gate(&c, 0x1000, 0x1000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 0x1001, 0x2000) == SYLE_BAD_ADDRESS);
    assert(syle_vmx_gate(&c, 1ull << 48, 0x2000) == SYLE_BAD_ADDRESS);
    c.basic |= 1ull << 48;
    assert(syle_vmx_gate(&c, 1ull << 32, 0x2000) == SYLE_BAD_ADDRESS);
    assert(sizeof(struct syle_vmx_result) == 32);
    puts("VMX lifecycle: admission, every instruction failure, cleanup and 1000 cycles PASS");
}
