#include "cpu_native.h"

#include <stddef.h>

#ifdef SYLE_HOST_PARALLEL
    extern "C" {
    #include "../../../include/syle/host_cpu.h"
    }
#endif

static_assert(offsetof(struct lvn_context, cr2) == 120, "cr2 offset");
static_assert(offsetof(struct lvn_context, host_cr2) == 128, "host cr2 offset");
static_assert(offsetof(struct lvn_context, resume) == 136, "resume offset");
static_assert(offsetof(struct lvn_context, entry_status) == 140, "status offset");
static_assert(offsetof(struct lvn_context, host_dr6) == 152, "dr6 offset");
static_assert(offsetof(struct lvn_context, host_gdtr) == 160, "gdtr offset");
static_assert(offsetof(struct lvn_context, host_idtr) == 170, "idtr offset");
    static_assert(offsetof(struct lvn_context, guest_dr6) == 216, "guest DR6 offset");

volatile uint64_t lvn_armed_rip;
static_assert(offsetof(struct lvn_context, fault_slot) == 184, "fault slot offset");
static_assert(offsetof(struct lvn_context, entry_tsc) == 200, "entry TSC offset");
static_assert(offsetof(struct lvn_context, exit_tsc) == 208, "exit TSC offset");
#ifndef SYLE_HOST_PARALLEL
    static volatile uint64_t ap_armed_rip;
    static lvn_context ap_probe = [] {
        lvn_context c{};
        c.fault_slot = &ap_armed_rip;
        return c;
    }();
#endif

extern "C" const uint8_t lvn_exception_hook_present __attribute__((weak));
extern "C" char lvn_rd_fault[], lvn_wr_fault[], lvn_fxsave_fault[], lvn_fxload_fault[], lvn_false[];
extern "C" char lvn_rsp_fault[], lvn_rip_fault[], lvn_early_fail[];
extern "C" char lvn_launch_fault[], lvn_resume_fault[], lvn_entry_fail[];
extern "C" bool lvn_read_raw(void *, uint32_t, uint64_t *), lvn_write_raw(void *, uint32_t, uint64_t);
extern "C" bool lvn_save_raw(void *, uint8_t *), lvn_load_raw(void *, const uint8_t *), lvn_enter_raw(void *);

bool lvn_fault_fixup(unsigned vector, uint64_t *rip) {
    if (!rip || (vector != 6 && vector != 13) || !lvn_armed_rip || *rip != lvn_armed_rip)
        return false;
    uint64_t next = 0;
    if (*rip == (uintptr_t)lvn_rd_fault || *rip == (uintptr_t)lvn_wr_fault || *rip == (uintptr_t)lvn_fxsave_fault ||
        *rip == (uintptr_t)lvn_fxload_fault)
        next = (uintptr_t)lvn_false;
    else if (*rip == (uintptr_t)lvn_rsp_fault || *rip == (uintptr_t)lvn_rip_fault)
        next = (uintptr_t)lvn_early_fail;
    else if (*rip == (uintptr_t)lvn_launch_fault || *rip == (uintptr_t)lvn_resume_fault)
        next = (uintptr_t)lvn_entry_fail;
    if (!next)
        return false;
    lvn_armed_rip = 0;
    *rip = next;
    return true;
}

static bool allowed(const struct lvn_context *c) {
    uint16_t cs;
    uint64_t flags;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    if (cs & 3)
        return false;
    __asm__ volatile("pushfq;pop %0" : "=r"(flags));
    return !(flags & 0x600) &&
           (c && c->fault_slot ? !*c->fault_slot
                               : !lvn_armed_rip && &lvn_exception_hook_present && lvn_exception_hook_present == 1);
}

static bool listed(uint32_t n) {
    for (unsigned i = 0; i < LVS_MSR_COUNT; i++)
        if (n == lvs_msr_ids[i])
            return true;
    return false;
}

static bool readable(uint32_t n) {
    if (listed(n))
        return true;
    switch (n) {
        case 0x3a:
        case 0x480:
        case 0x481:
        case 0x482:
        case 0x483:
        case 0x484:
        case 0x485:
        case 0x486:
        case 0x487:
        case 0x488:
        case 0x489:
        case 0x48b:
        case 0x48c:
        case 0x48d:
        case 0x48e:
        case 0x48f:
        case 0x490:
        case 0x1d9:
        case 0x277:
        case 0x174:
        case 0x175:
        case 0x176:
        case 0xc0000080:
        case 0xc0000100:
        case 0xc0000101:
            return true;
        default:
            return false;
    }
}

bool lvn_read_msr(void *ctx, uint32_t n, uint64_t *v) {
    return v && readable(n) && allowed(static_cast<lvn_context *>(ctx)) && lvn_read_raw(ctx, n, v);
}
#ifdef MG_HOST_CLOCK
    /* Exact read-only Hyper-V reference counter. Caller verifies Hv#1 and feature
     * advertisement; reuse the armed #GP/#UD fixup, never a naked RDMSR. */
    extern "C" bool lvn_read_clock_reference(uint64_t *v) {
        return v && allowed(0) && lvn_read_raw(0, 0x40000020, v);
    }
#endif

#ifdef SYLE_HOST_PARALLEL
    bool lvn_read_ap_msr(uint32_t n, uint64_t *v) {
        lvn_context probe{};
        probe.fault_slot = smp_cpu_vmx_fault_slot();
        return probe.fault_slot && lvn_read_msr(&probe, n, v);
    }
#else
    bool lvn_read_ap_msr(uint32_t n, uint64_t *v) {
        return lvn_read_msr(&ap_probe, n, v);
    }
#endif

bool lvn_write_msr(void *ctx, uint32_t n, uint64_t v) {
    auto *c = static_cast<lvn_context *>(ctx);
    return c && c->enabled && listed(n) && allowed(c) && lvn_write_raw(ctx, n, v);
}
    constexpr uint32_t native_osxsave = UINT32_C(1) << 18;
    constexpr uint32_t native_fsgsbase = UINT32_C(1) << 16;

    static uint64_t native_cr4(void) {
        uint64_t v;
        __asm__ volatile("mov %%cr4,%0" : "=r"(v));
        return v;
    }

    static void native_set_cr4(uint64_t v) {
        __asm__ volatile("mov %0,%%cr4" ::"r"(v) : "memory");
    }

    static void native_xcr0(uint32_t v) {
        __asm__ volatile("xsetbv" ::"c"(0), "a"(v), "d"(0) : "memory");
    }

    /* The owner has no live extended components beyond x87/SSE. The guest is
     * limited to those same components. Each image includes XSTATE_BV. */
    static bool legacy_xstate(struct lvn_context *c, uint8_t *v, bool restore) {
        if ((uintptr_t)v & 63)
            return false;
        uint64_t cr4 = native_cr4();
        native_set_cr4(cr4 | native_osxsave);
        if (c->owner_xcr0 != 3)
            native_xcr0(3);
        if (restore)
            __asm__ volatile("xrstor64 (%0)" ::"r"(v), "a"(3), "d"(0) : "memory");
        else
            __asm__ volatile("xsave64 (%0)" ::"r"(v), "a"(3), "d"(0) : "memory");
        if (c->owner_xcr0 != 3)
            native_xcr0(c->owner_xcr0);
        native_set_cr4(cr4);
        return true;
    }

static bool save(void *ctx, uint8_t *v) {
    auto *c = static_cast<lvn_context *>(ctx);
    if (!c || !c->enabled || !v || ((uintptr_t)v & 15) || !allowed(c))
        return false;
    if (c->extra_cr4 & native_osxsave)
        return legacy_xstate(c, v, false);

    return lvn_save_raw(ctx, v);
}

static bool load(void *ctx, const uint8_t *v) {
    auto *c = static_cast<lvn_context *>(ctx);
    if (!c || !c->enabled || !v || ((uintptr_t)v & 15) || !allowed(c))
        return false;
    uint32_t mx = (uint32_t)v[24] | ((uint32_t)v[25] << 8) | ((uint32_t)v[26] << 16) | ((uint32_t)v[27] << 24);
    if (mx & ~c->mxcsr_mask)
        return false;
    if (c->extra_cr4 & native_osxsave) {
        if (v[512] & ~3u)
            return false;
        for (unsigned i = 513; i < 576; i++)
            if (v[i])
                return false;
        return legacy_xstate(c, (uint8_t *)v, true);
    }

    return lvn_load_raw(ctx, v);
}

bool lvn_xstate_save(void *ctx, uint64_t *xcr0_out, uint8_t *fx_out, uint64_t *xstate_bv_out) {
    auto *c = static_cast<lvn_context *>(ctx);
    if (!c || !c->enabled || !fx_out || !allowed(c))
        return false;
    alignas(64) uint8_t buf[576]{};
    if (!save(c, buf))
        return false;
    for (unsigned i = 0; i < 512u; ++i)
        fx_out[i] = buf[i];
    if (xstate_bv_out) {
        if (c->extra_cr4 & native_osxsave) {
            uint64_t bv = 0;
            for (unsigned i = 0; i < 8u; ++i)
                bv |= static_cast<uint64_t>(buf[512u + i]) << (i * 8u);
            *xstate_bv_out = bv;
        } else {
            *xstate_bv_out = 3u;
        }
    }
    if (xcr0_out)
        *xcr0_out = (c->extra_cr4 & native_osxsave) ? static_cast<uint64_t>(c->guest_xcr0) : 1u;
    return true;
}

bool lvn_xstate_load(void *ctx, uint64_t xcr0_in, const uint8_t *fx_in, uint64_t xstate_bv_in, bool is_guest) {
    auto *c = static_cast<lvn_context *>(ctx);
    if (!c || !c->enabled || !fx_in || !allowed(c))
        return false;
    if (is_guest) {
        if (c->extra_cr4 & native_osxsave) {
            if (xcr0_in != 1u && xcr0_in != 3u)
                return false;
        } else if (xcr0_in != 1u) {
            return false;
        }
    }
    if ((c->extra_cr4 & native_osxsave) && (xstate_bv_in & ~UINT64_C(3)) != 0u)
        return false;
    alignas(64) uint8_t buf[576]{};
    for (unsigned i = 0; i < 512u; ++i)
        buf[i] = fx_in[i];
    if (c->extra_cr4 & native_osxsave) {
        for (unsigned i = 0; i < 8u; ++i)
            buf[512u + i] = static_cast<uint8_t>((xstate_bv_in >> (i * 8u)) & 0xffu);
    }
    if (!load(c, buf))
        return false;
    if (is_guest && (c->extra_cr4 & native_osxsave))
        c->guest_xcr0 = static_cast<uint32_t>(xcr0_in);
    return true;
}

static void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}
    static bool pmu_vmread(uint64_t field, uint64_t *value) {
        unsigned char bad;
        __asm__ volatile("vmread %2,%1;setna %0" : "=qm"(bad), "=r"(*value) : "r"(field) : "cc", "memory");
        return !bad;
    }

    static bool pmu_vmwrite(uint64_t field, uint64_t value) {
        unsigned char bad;
        __asm__ volatile("vmwrite %1,%2;setna %0" : "=qm"(bad) : "r"(value), "r"(field) : "cc", "memory");
        return !bad;
    }

    /* Runs on the VMCS owner with interrupts disabled. Syle reserves two idle
     * counters. VM entry enables them and VM exit stops them in hardware. */
    static bool lvn_pmu_probe(struct lvn_context *c) {
        uint32_t a, b, x, d;
        cpuid(0, &a, &b, &x, &d);
        if (a < 0xa)
            return false;
        cpuid(0xa, &a, &b, &x, &d);
        if ((a & 255) < 2 || ((a >> 8) & 255) < 2 || ((a >> 16) & 255) < 40 || (a >> 24) < 2 || (b & 3))
            return false;
        uint64_t basic, entry, exit, value;
        if (!lvn_read_raw(c, 0x480, &basic))
            return false;
        bool true_controls = (basic & (UINT64_C(1) << 55)) != 0;
        if (!lvn_read_raw(c, true_controls ? 0x490 : 0x484, &entry) ||
            !lvn_read_raw(c, true_controls ? 0x48f : 0x483, &exit) || !(entry & (UINT64_C(1) << 45)) ||
            !(exit & (UINT64_C(1) << 44)))
            return false;
        if (!lvn_read_raw(c, 0x38f, &value) || !gpm_valid_global(value))
            return false;
        const uint32_t reserved[] = {0x186, 0x187, 0xc1, 0xc2};
        for (unsigned i = 0; i < sizeof reserved / sizeof *reserved; i++)
            if (!lvn_read_raw(c, reserved[i], &value) || value)
                return false;
        return true;
    }

    static bool lvn_enter_counted(struct lvn_context *c) {
        const uint32_t fields[] = {0x2808, 0x2c04, 0x4012, 0x400c};
        uint64_t old[4], delta[GPM_COUNTERS] = {0};
        uint32_t events[GPM_COUNTERS], mask = 0;
        for (unsigned i = 0; i < 4; i++)
            if (!pmu_vmread(fields[i], &old[i]))
                return false;
        for (unsigned i = 0; i < GPM_COUNTERS; i++) {
            events[i] = gpm_event(&c->pmu, i);
            if (events[i])
                mask |= 1u << i;
        }
        const uint64_t values[] = {mask, 0, old[2] | (1u << 13), old[3] | (1u << 12)};
        uint64_t host_global;
        if (!lvn_read_raw(c, 0x38f, &host_global) || !gpm_valid_global(host_global))
            return false;
        if (host_global && !lvn_write_raw(c, 0x38f, 0))
            return false;
        unsigned installed = 0, armed = 0;
        bool ran = false;
        for (; installed < 4; installed++)
            if (!pmu_vmwrite(fields[installed], values[installed]))
                goto restore;
        for (; armed < GPM_COUNTERS; armed++)
            if (!lvn_write_raw(c, 0x186 + armed, events[armed]))
                goto restore;
        ran = lvn_enter_raw(c);
    restore:
        /* Once the guest has executed, failure to recover owner state is fatal. */
        while (armed) {
            unsigned i = --armed;
            if (!lvn_read_raw(c, 0xc1 + i, &delta[i]) || !lvn_write_raw(c, 0x186 + i, 0) || !lvn_write_raw(c, 0xc1 + i, 0))
                __builtin_trap();
        }
        while (installed) {
            unsigned i = --installed;
            if (!pmu_vmwrite(fields[i], old[i]))
                __builtin_trap();
        }
        if (host_global && !lvn_write_raw(c, 0x38f, host_global))
            __builtin_trap();
        if (ran)
            for (unsigned i = 0; i < GPM_COUNTERS; i++)
                if (events[i])
                    gpm_account(&c->pmu, i, delta[i]);
        return ran;
    }


static bool native_exit_read(void *, uint32_t field, uint64_t *value) {
    unsigned char bad;
    __asm__ volatile("vmread %2,%1;setna %0" : "=qm"(bad), "=r"(*value) : "r"((uint64_t)field) : "cc", "memory");
    return !bad;
}

static uint64_t native_exit_identity(void *) {
    uint64_t current;
    unsigned char bad;
    __asm__ volatile("vmptrst %1;setna %0" : "=qm"(bad), "=m"(current)::"cc", "memory");
    return bad || current == UINT64_MAX ? 0 : current;
}

bool lvn_enter(void *ctx) {
    auto *c = static_cast<lvn_context *>(ctx);
    if (c)
        c->exit = {};
    if (!c || !c->enabled || c->resume > 1 || !allowed(c))
        return false;
    bool switch_xcr = (c->extra_cr4 & native_osxsave) && c->guest_xcr0 != c->owner_xcr0;
    uint64_t cr4 = 0;
    if (switch_xcr) {
        cr4 = native_cr4();
        native_set_cr4(cr4 | native_osxsave);
        native_xcr0(c->guest_xcr0);
        native_set_cr4(cr4);
    }
    bool ran = c->pmu_available && (gpm_event(&c->pmu, 0) || gpm_event(&c->pmu, 1)) ? lvn_enter_counted(c)
                                                                                    : lvn_enter_raw(ctx);
    if (switch_xcr) {
        native_set_cr4(cr4 | native_osxsave);
        native_xcr0(c->owner_xcr0);
        native_set_cr4(cr4);
    }
    if (ran)
        (void)cpu_exit_capture(&c->exit, c, native_exit_read, native_exit_identity);
    return ran;

}

static bool probe_owner_xcr0(struct lvn_context *c, uint64_t fixed1, uint64_t cr4, uint32_t *out_xcr0) {
    (void)c;
    uint32_t a, b, x, d;
    cpuid(0, &a, &b, &x, &d);
    const uint32_t max_leaf = a;
    cpuid(1, &a, &b, &x, &d);
    if (max_leaf >= 13 && (x & (1u << 26)) && (fixed1 & native_osxsave)) {
        cpuid(13, &a, &b, &x, &d);
        if ((a & 3) == 3) {
            native_set_cr4(cr4 | native_osxsave);
            __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
            if (d || (a != 1 && a != 3)) {
                /* Bare-metal UEFI may leave AVX (XCR0=7) enabled; normalize to XCR0=1
                 * since Syle kernel uses -mgeneral-regs-only and manages guest XCR0. */
                __asm__ volatile("xsetbv" ::"a"(1u), "d"(0u), "c"(0u) : "memory");
                a = 1;
                d = 0;
            }
            native_set_cr4(cr4);
            if (!d && (a == 1 || a == 3)) {
                *out_xcr0 = a;
                return true;
            }
        }
    }
    return false;
}

static bool bind(struct lvn_context *c, struct lvs_ops *o) {
    if (!c || !o || c->enabled || !allowed(c))
        return false;
    uint32_t a, b, x, d;
    cpuid(0, &a, &b, &x, &d);
    if (a < 1 || b != 0x756e6547 || d != 0x49656e69 || x != 0x6c65746e)
        return false;
    cpuid(1, &a, &b, &x, &d);
    if (!(x & (1u << 5)) || (d & ((1u << 24) | (1u << 25) | (1u << 26))) != ((1u << 24) | (1u << 25) | (1u << 26)))
        return false;
    cpuid(0x80000000, &a, &b, &x, &d);
    if (a < 0x80000001)
        return false;
    cpuid(0x80000001, &a, &b, &x, &d);
    if ((d & ((1u << 11) | (1u << 27) | (1u << 29))) != ((1u << 11) | (1u << 27) | (1u << 29)))
        return false;
    uint64_t cr0, cr4, dr7;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    __asm__ volatile("mov %%dr7,%0" : "=r"(dr7));
    if (dr7 != 0x400 || (cr0 & 12) || !(cr4 & (1u << 9)) || (cr4 & ((1u << 12) | (1u << 18) | (1u << 22) | (1u << 23))))
        return false;
    uint64_t value;
    if (!lvn_read_msr(c, 0x1d9, &value) || value)
        return false;
    for (unsigned i = 0; i < LVS_MSR_COUNT; i++)
        if (!lvn_read_msr(c, lvs_msr_ids[i], &value))
            return false;
    alignas(16) uint8_t fx[512] = {0};
    if (!lvn_save_raw(c, fx))
        return false;
    uint32_t mask = (uint32_t)fx[28] | ((uint32_t)fx[29] << 8) | ((uint32_t)fx[30] << 16) | ((uint32_t)fx[31] << 24);
    c->mxcsr_mask = mask ? mask : 0xffbf;
        c->guest_dr6 = UINT64_C(0xffff0ff0);
        uint64_t fixed1;
        if (!lvn_read_msr(c, 0x489, &fixed1))
            return false;
        cpuid(0, &a, &b, &x, &d);
        uint32_t max_leaf = a;
        if (max_leaf >= 7) {
            cpuid(7, &a, &b, &x, &d);
            if (b & 1)
                c->extra_cr4 = fixed1 & native_fsgsbase;
        }
        uint32_t owner_xcr0 = 0;
        if (probe_owner_xcr0(c, fixed1, cr4, &owner_xcr0)) {
            c->extra_cr4 |= native_osxsave;
            c->owner_xcr0 = owner_xcr0;
            c->guest_xcr0 = 1;
        }
        c->pmu_available = lvn_pmu_probe(c);
        gpm_reset(&c->pmu);

    c->enabled = true;
    *o = (struct lvs_ops){c, save, load, lvn_read_msr, lvn_write_msr, lvn_enter};
    return true;
}

bool lvn_bind(struct lvn_context *c, struct lvs_ops *o) {
    return c && !c->fault_slot && bind(c, o);
}
#ifdef SYLE_HOST_PARALLEL
    bool lvn_bind_ap(struct lvn_context *c, struct lvs_ops *o) {
        if (!c || c->enabled || c->fault_slot)
            return false;
        c->fault_slot = smp_cpu_vmx_fault_slot();
        if (c->fault_slot && bind(c, o))
            return true;
        c->fault_slot = 0;
        return false;
    }
#else
    bool lvn_bind_ap(struct lvn_context *c, struct lvs_ops *o) {
        if (!c || c->enabled || c->fault_slot)
            return false;
        c->fault_slot = &ap_armed_rip;
        if (bind(c, o))
            return true;
        c->fault_slot = 0;
        return false;
    }
#endif

bool lvn_rebind_fault_slot(struct lvn_context *c, bool is_ap) {
    if (!c)
        return false;
    /* Before initial lvn_bind / lvn_bind_ap completes, leave fault_slot unset so
     * first-time Host Parallel AP binding (FMP_BIND_VCPU -> lvn_bind_ap) can claim it. */
    if (!c->enabled)
        return true;
    volatile uint64_t *new_slot = 0;
    if (is_ap) {
#ifdef SYLE_HOST_PARALLEL
        new_slot = smp_cpu_vmx_fault_slot();
        if (!new_slot)
            return false;
#else
        new_slot = &ap_armed_rip;
#endif
    }
    volatile uint64_t *const prev_slot = c->fault_slot;
    c->fault_slot = new_slot;
    if (c->extra_cr4 & native_osxsave) {
        uint64_t fixed1 = 0;
        if (!allowed(c) || !lvn_read_msr(c, 0x489, &fixed1)) {
            c->fault_slot = prev_slot;
            return false;
        }
        uint32_t new_owner_xcr0 = 0;
        if (!probe_owner_xcr0(c, fixed1, native_cr4(), &new_owner_xcr0)) {
            c->fault_slot = prev_slot;
            return false;
        }
        c->owner_xcr0 = new_owner_xcr0;
    }
    return true;
}
