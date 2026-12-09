#ifndef SYLE_HV_RETIRE_H
#define SYLE_HV_RETIRE_H

#include <stdbool.h>
#include <stdint.h>

#include "hw_field.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct vmx_retirement {
            uint64_t flags, blocking;
    };

    /* Restricted admission for quiet instruction retirement without guest debug delivery. */
    static inline bool vmx_quiet_retirement_valid(uint64_t flags, uint64_t blocking) {
        return (flags & 2u) && !(flags & 0x100u) && !(blocking & ~UINT64_C(0xb)) && (blocking & 3u) != 3u &&
               (!(blocking & 1u) || (flags & 0x200u));
    }

    static inline bool vmx_capture_quiet_retirement(struct vmx_retirement *out, void *ctx,
                                                    bool (*read)(void *, uint32_t, uint64_t *)) {
        if (!out || !read)
            return false;
        const uint32_t fields[6] = {
            syle_hw_field_id(SYLE_HW_GUEST_RFLAGS),
            syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY),
            syle_hw_field_id(SYLE_HW_GUEST_PENDING_DEBUG),
            syle_hw_field_id(SYLE_HW_GUEST_DR7),
            syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO),
            syle_hw_field_id(SYLE_HW_IDT_VECTORING_INFO),
        };
        uint64_t v[6];
        for (unsigned i = 0; i < 6u; i++) {
            if (!read(ctx, fields[i], &v[i]))
                return false;
        }
        if (!vmx_quiet_retirement_valid(v[0], v[1]) || v[2] || v[3] != 0x400u || v[4] || v[5] > UINT32_MAX ||
            (v[5] & UINT64_C(0x80000000)))
            return false;
        out->flags = v[0];
        out->blocking = v[1];
        return true;
    }

    /* Commit an already validated instruction: RF first, STI/MOV-SS shadow next, RIP last. */
    static inline bool vmx_retire(uint64_t flags, uint64_t blocking, uint64_t next, const bool *failed,
                                  const bool *busy, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
        if (!failed || !busy || *failed || !*busy || !write)
            return false;
        if ((flags & 0x10000u) &&
            (!write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), flags & ~UINT64_C(0x10000)) || *failed || !*busy))
            return false;
        if ((blocking & 3u) &&
            (!write(ctx, syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY), blocking & ~UINT64_C(3)) || *failed ||
             !*busy))
            return false;
        return write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), next) && !*failed && *busy;
    }

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_RETIRE_H */
