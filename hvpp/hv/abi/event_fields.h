#ifndef SYLE_VMX_EVENT_FIELDS_H
#define SYLE_VMX_EVENT_FIELDS_H
#include <stdbool.h>
#include <stdint.h>

/* Internal operations on the caller's selected stopped VMCS. Guard addresses
 * remain stable and callbacks must not reset them. The caller owns event
 * admission and software publication; this layer only transfers fields.
 * No partial write may be retried. Reads may be retried unless reentry poisons
 * the guard. These guards do not provide cross-CPU synchronization. */
static inline bool vmx_event_fields_write(bool *failed, bool *busy, void *ctx,
                                          bool (*write)(void *, uint32_t, uint64_t), const uint32_t *fields,
                                          const uint64_t *values, unsigned count) {
    if (*failed || *busy) {
        *failed = true;
        return false;
    }
    *busy = true;
    for (unsigned i = 0; i < count; i++) {
        if (!write(ctx, fields[i], values[i]) || *failed || !*busy) {
            *failed = true;
            *busy = false;
            return false;
        }
    }
    *busy = false;
    return true;
}

static inline bool vmx_event_fields_match(bool *failed, bool *busy, void *ctx,
                                          bool (*read)(void *, uint32_t, uint64_t *), const uint32_t *fields,
                                          const uint64_t *values, unsigned count) {
    if (*failed || *busy) {
        *failed = true;
        return false;
    }
    *busy = true;
    for (unsigned i = 0; i < count; i++) {
        uint64_t value;
        if (!read(ctx, fields[i], &value) || *failed || !*busy || value != values[i]) {
            *busy = false;
            return false;
        }
    }
    *busy = false;
    return true;
}
#endif
