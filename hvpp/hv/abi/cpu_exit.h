#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Captured on the VMCS owner before another entry/selection. Optional fields
 * must only be consumed when their corresponding valid bit is present. */
enum cpu_exit_valid {
    CPU_EXIT_BASIC = 1u,
    CPU_EXIT_QUALIFICATION = 2u,
    CPU_EXIT_LENGTH = 4u,
    CPU_EXIT_GPA = 8u,
    CPU_EXIT_GLA = 16u,
    CPU_EXIT_EVENTS = 32u
};

struct cpu_exit_snapshot {
        uint64_t vmcs, rip, rflags, qualification, gpa, gla;
        uint32_t reason, length, valid;
        uint32_t vectoring, interruption;
};

typedef bool (*cpu_exit_read_fn)(void *, uint32_t, uint64_t *);
typedef uint64_t (*cpu_exit_identity_fn)(void *);

/* Transactional capture: failure never publishes a partial or previous exit. */
static inline bool cpu_exit_capture(struct cpu_exit_snapshot *out, void *ctx, cpu_exit_read_fn read,
                                    cpu_exit_identity_fn identity) {
    if (!out)
        return false;
    const struct cpu_exit_snapshot empty = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    *out = empty;
    if (!read || !identity)
        return false;
    struct cpu_exit_snapshot next = empty;
    next.vmcs = identity(ctx);
    uint64_t reason = 0, length = 0;
    if (!next.vmcs || !read(ctx, 0x4402, &reason) || reason > UINT32_MAX || (reason & (1u << 31)) ||
        !read(ctx, 0x681e, &next.rip) || !read(ctx, 0x6820, &next.rflags))
        return false;
    next.reason = (uint32_t)reason;
    uint64_t vectoring = 0, interruption = 0;
    if (!read(ctx, 0x4408, &vectoring) || vectoring > UINT32_MAX || !read(ctx, 0x4404, &interruption) ||
        interruption > UINT32_MAX)
        return false;
    next.vectoring = (uint32_t)vectoring;
    next.interruption = (uint32_t)interruption;
    next.valid = CPU_EXIT_BASIC | CPU_EXIT_EVENTS;
    const uint32_t basic = next.reason & 0xffffu;
    switch (basic) {
        case 0:
        case 54:
        case 14:
        case 28:
        case 29:
        case 30:
        case 48:
            if (!read(ctx, 0x6400, &next.qualification))
                return false;
            next.valid |= CPU_EXIT_QUALIFICATION;
            break;
        default:
            break;
    }
    switch (basic) {
        case 10:
        case 12:
        case 14:
        case 15:
        case 16:
        case 18:
        case 28:
        case 29:
        case 30:
        case 31:
        case 32:
        case 40:
        case 55:
            if (!read(ctx, 0x440c, &length) || length > 15)
                return false;
            next.length = (uint32_t)length;
            next.valid |= CPU_EXIT_LENGTH;
            break;
        default:
            break;
    }
    if (basic == 48 || basic == 49) {
        if (!read(ctx, 0x2400, &next.gpa))
            return false;
        next.valid |= CPU_EXIT_GPA;
        if (basic == 48 && (next.qualification & (1u << 7))) {
            if (!read(ctx, 0x640a, &next.gla))
                return false;
            next.valid |= CPU_EXIT_GLA;
        }
    }
    if (identity(ctx) != next.vmcs)
        return false;
    *out = next;
    return true;
}
