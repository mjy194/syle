#ifndef SYLE_GUEST_CONTROL_ABI_H
#define SYLE_GUEST_CONTROL_ABI_H
#include <stdint.h>
#include "kernel_limits.h"
/* int 0x80: rax=operation; rdi=handle (zero for create); rsi=argument.
 * No user pointers, host addresses, flags or arbitrary images are accepted.
 * Successful create returns a positive handle, status a state, console recv
 * a byte. START/STEP return SYLE_GUEST_POWERED_OFF on guest shutdown.
 * CONSOLE_SPACE returns 0..16 RX slots, only while RUNNING, with argument0.
 * It does not reserve capacity: use only in the serialized single-BSP manager,
 * with no intervening STEP or other producer before SEND. SEND errors are fatal
 * to a transfer; never retry a byte after an ambiguous failure.
 * REAP(0,0) cleans the owner slot after failed-create quarantine.
 * Errors are sign-extended negative enum values in rax. */
enum syle_guest_call { SYLE_GUEST_CREATE=16, SYLE_GUEST_START,
    SYLE_GUEST_STOP, SYLE_GUEST_STATUS, SYLE_GUEST_DESTROY, SYLE_GUEST_REAP, SYLE_GUEST_STEP,
    SYLE_GUEST_CONSOLE_SEND, SYLE_GUEST_CONSOLE_RECV, SYLE_GUEST_CONSOLE_SPACE,
    /* CREATE_SECONDARY(0, BOOT_PROFILE) returns a positive independent handle.
     * REAP_SECONDARY(0, 0) drains only that slot. ROUND(primary, secondary)
     * requires both RUNNING. Errors take precedence over POWERED_OFF. */
    SYLE_GUEST_CREATE_SECONDARY=26, SYLE_GUEST_REAP_SECONDARY=27, SYLE_GUEST_ROUND=28,
    /* C accepts BOOT_PROFILE or, with nested VMX, NESTED_BOOT_PROFILE.
     * ROUND_POOL(0, mask) steps
     * exactly the RUNNING slots (A=1, B=2, C=4). Empty masks are invalid.
     * Return values and error precedence match ROUND. */
    SYLE_GUEST_CREATE_TERTIARY=29, SYLE_GUEST_REAP_TERTIARY=30, SYLE_GUEST_ROUND_POOL=31,
    /* CREATE_SLOT(index, argument) and REAP_SLOT(index, 0) take a zero-based
     * slot in rdi. All CREATE operations accept the same vCPU count encoding.
     * B accepts only BOOT_PROFILE. Runtime information is provided by Ring3's gate. */
    SYLE_GUEST_CREATE_SLOT=32, SYLE_GUEST_REAP_SLOT=33, SYLE_GUEST_RUNTIME_INFO=34
};
enum syle_guest_state { SYLE_GUEST_EMPTY=0, SYLE_GUEST_READY,
    SYLE_GUEST_RUNNING, SYLE_GUEST_STOPPED, SYLE_GUEST_QUARANTINED, SYLE_GUEST_POWERED_OFF };
enum syle_guest_error { SYLE_GUEST_EINVAL=1, SYLE_GUEST_EPERM,
    SYLE_GUEST_ENOENT, SYLE_GUEST_EBUSY, SYLE_GUEST_ESTATE,
    SYLE_GUEST_ENOTSUP, SYLE_GUEST_EBACKEND, SYLE_GUEST_EQUARANTINED,
    SYLE_GUEST_EEXHAUSTED };
#define SYLE_GUEST_BOOT_PROFILE 1u
#define SYLE_GUEST_NESTED_BOOT_PROFILE 2u
#define SYLE_GUEST_MAX_VCPUS SYLE_MAX_CPUS
#ifdef __cplusplus
static_assert(SYLE_GUEST_MAX_VCPUS == SYLE_MAX_CPUS && SYLE_GUEST_MAX_VCPUS > 0u,
              "SYLE_GUEST_MAX_VCPUS must match SYLE_MAX_CPUS");
#else
_Static_assert(SYLE_GUEST_MAX_VCPUS == SYLE_MAX_CPUS && SYLE_GUEST_MAX_VCPUS > 0u,
               "SYLE_GUEST_MAX_VCPUS must match SYLE_MAX_CPUS");
#endif
/* Runtime SMP create argument. Bits 0..7 hold the profile. The remaining
 * bits hold the vCPU count, with zero selecting the slot's default. */
#define SYLE_GUEST_CREATE_PROFILE_MASK UINT64_C(0xff)
#define SYLE_GUEST_CREATE_VCPU_SHIFT 8
#endif
