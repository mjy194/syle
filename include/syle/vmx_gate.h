#ifndef SYLE_VMX_GATE_H
#define SYLE_VMX_GATE_H
/* Pure C11 / C++20 VMX capability gate and error contract.
 * Zero libc or OS headers: usable by Linux Kbuild, Windows WDK, host tests, and freestanding hvpp/. */

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long long syle_u64;
typedef unsigned int syle_u32;

#define SYLE_VMXE (1ull << 13)
#define SYLE_VMX_BASIC_32BIT_ADDR (1ull << 48)
#define SYLE_VMX_GATE_ALLOW_NESTED (1u << 0)

enum syle_vmx_error {
    SYLE_OK = 0,
    SYLE_NOT_INTEL_VMX,
    SYLE_HYPERVISOR_PRESENT,
    SYLE_FEATURE_UNLOCKED,
    SYLE_FIRMWARE_DISABLED,
    SYLE_BAD_BASIC,
    SYLE_ALREADY_OWNED,
    SYLE_CR0_INVALID,
    SYLE_CR4_INVALID,
    SYLE_BAD_ADDRESS,
    SYLE_INSTRUCTION_FAILED,
    SYLE_CURRENT_MISMATCH,
    SYLE_QUARANTINED
};

struct syle_vmx_caps {
    syle_u64 feature, basic, cr0, cr4, cr0_fixed0, cr0_fixed1, cr4_fixed0, cr4_fixed1;
    syle_u32 intel_vmx, hypervisor, physical_bits, flags;
};

static inline int syle_vmx_requires_32bit_phys(syle_u64 basic)
{
    return (basic & SYLE_VMX_BASIC_32BIT_ADDR) != 0ull;
}

static inline unsigned syle_vmx_gate_caps(const struct syle_vmx_caps *c)
{
    unsigned size;
    syle_u64 cr4;
    if (!c) return SYLE_BAD_BASIC;
    if (!c->intel_vmx) return SYLE_NOT_INTEL_VMX;
    if (c->hypervisor && !(c->flags & SYLE_VMX_GATE_ALLOW_NESTED))
        return SYLE_HYPERVISOR_PRESENT;
    if (!(c->feature & 1ull)) return SYLE_FEATURE_UNLOCKED;
    if (!(c->feature & 4ull)) return SYLE_FIRMWARE_DISABLED;
    size = (unsigned)((c->basic >> 32) & 0x1fffu);
    if (!size || size > 4096u || (c->basic & (1ull << 31)) ||
        ((c->basic >> 50) & 15u) != 6u)
        return SYLE_BAD_BASIC;
    if (c->cr4 & SYLE_VMXE) return SYLE_ALREADY_OWNED;
    if ((c->cr0 & c->cr0_fixed0) != c->cr0_fixed0 || (c->cr0 & ~c->cr0_fixed1))
        return SYLE_CR0_INVALID;
    cr4 = c->cr4 | SYLE_VMXE;
    if ((cr4 & c->cr4_fixed0) != c->cr4_fixed0 || (cr4 & ~c->cr4_fixed1))
        return SYLE_CR4_INVALID;
    return SYLE_OK;
}

static inline unsigned syle_vmx_gate_addrs(const struct syle_vmx_caps *c, syle_u64 on, syle_u64 vmcs)
{
    if (!c) return SYLE_BAD_ADDRESS;
    if (c->physical_bits < 32u || c->physical_bits > 52u || !on || !vmcs ||
        on == vmcs || ((on | vmcs) & 4095ull) ||
        ((on | vmcs) >> c->physical_bits) ||
        (syle_vmx_requires_32bit_phys(c->basic) && ((on | vmcs) >> 32)))
        return SYLE_BAD_ADDRESS;
    return SYLE_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* SYLE_VMX_GATE_H */
