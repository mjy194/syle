#include "events.h"

namespace {

    constexpr uint32_t kVmcsEntryIntrInfo = 0x4016u;
    constexpr uint32_t kVmcsEntryErrorCode = 0x4018u;
    constexpr uint32_t kVmcsEntryInsnLen = 0x401au;
    constexpr uint32_t kVmcsGuestRflags = 0x6820u;

    bool write_event_fields(bool *failed, bool *busy, void *ctx, bool (*write)(void *, uint32_t, uint64_t),
                            const uint32_t *fields, const uint64_t *values, unsigned count) noexcept {
        *busy = true;
        for (unsigned i = 0; i < count; ++i) {
            if (!write(ctx, fields[i], values[i]) || *failed || !*busy) {
                *failed = true;
                *busy = false;
                return false;
            }
        }
        *busy = false;
        return true;
    }

    bool match_event_fields(bool *failed, bool *busy, void *ctx, bool (*read)(void *, uint32_t, uint64_t *),
                            const uint32_t *fields, const uint64_t *values, unsigned count) noexcept {
        *busy = true;
        for (unsigned i = 0; i < count; ++i) {
            uint64_t actual = 0;
            if (!read(ctx, fields[i], &actual) || *failed || !*busy || actual != values[i]) {
                *busy = false;
                return false;
            }
        }
        *busy = false;
        return true;
    }

}  // namespace

bool vcpu_gp_stage(struct vcpu_gp_event *s, uint64_t flags, void *c, bool (*w)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed || s->pending || !w)
        return false;
    const uint32_t fields[] = {kVmcsGuestRflags, kVmcsEntryErrorCode, kVmcsEntryInsnLen, kVmcsEntryIntrInfo};
    const uint64_t values[] = {flags | 0x10000u, 0, 0, UINT64_C(0x80000b0d)};
    if (!write_event_fields(&s->failed, &s->busy, c, w, fields, values, 4))
        return false;
    s->pending = true;
    return true;
}

bool vcpu_gp_complete(struct vcpu_gp_event *s, bool proven, uint32_t vector, uint32_t interruption, void *c,
                      bool (*w)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->failed || s->busy || !s->pending || !w) {
        s->failed = true;
        return false;
    }
    if (!proven || ((vector | interruption) & 0x80000000u))
        return false;
    const uint32_t fields[] = {kVmcsEntryIntrInfo, kVmcsEntryErrorCode, kVmcsEntryInsnLen};
    const uint64_t values[] = {0, 0, 0};
    if (!write_event_fields(&s->failed, &s->busy, c, w, fields, values, 3))
        return false;
    s->pending = false;
    return true;
}

bool vcpu_gp_entry(struct vcpu_gp_event *s, void *ctx, bool (*read)(void *, uint32_t, uint64_t *)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (!s->pending)
        return true;
    if (!read)
        return false;
    const uint32_t fields[] = {kVmcsEntryIntrInfo, kVmcsEntryErrorCode, kVmcsEntryInsnLen};
    const uint64_t values[] = {UINT64_C(0x80000b0d), 0, 0};
    return match_event_fields(&s->failed, &s->busy, ctx, read, fields, values, 3);
}

bool vcpu_debug_pf_configure(struct vcpu_debug_pf *s, bool wanted, void *ctx,
                             bool (*read)(void *, uint32_t, uint64_t *), bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (s->armed == wanted)
        return true;
    if (!read || !write)
        return false;
    uint64_t bitmap = 0;
    s->busy = true;
    if (!read(ctx, 0x4004u, &bitmap) || s->failed || !s->busy) {
        s->busy = false;
        return false;
    }
    const uint32_t fields[] = {0x4006u, 0x4008u, 0x4004u};
    const uint64_t values[] = {wanted ? UINT64_C(0x16) : UINT64_C(0), 0,
                               wanted ? (bitmap | 0x4000u) : (bitmap & ~UINT64_C(0x4000))};
    for (unsigned i = 0; i < 3; i++) {
        if (!write(ctx, fields[i], values[i]) || s->failed || !s->busy) {
            s->failed = true;
            s->busy = false;
            return false;
        }
    }
    s->armed = wanted;
    s->busy = false;
    return true;
}

bool vcpu_debug_pf_stage(struct vcpu_debug_pf *s, uint64_t flags, uint32_t error, void *ctx,
                         bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed || s->pending || !write)
        return false;
    const uint32_t fields[] = {kVmcsGuestRflags, kVmcsEntryErrorCode, kVmcsEntryInsnLen, kVmcsEntryIntrInfo};
    const uint64_t values[] = {flags | 0x10000u, error, 0, UINT64_C(0x80000b0e)};
    if (!write_event_fields(&s->failed, &s->busy, ctx, write, fields, values, 4))
        return false;
    s->error = error;
    s->pending = true;
    return true;
}

bool vcpu_debug_pf_complete(struct vcpu_debug_pf *s, bool proven, uint64_t vector, void *ctx,
                            bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->failed || s->busy || !s->pending || !write) {
        s->failed = true;
        return false;
    }
    if (!proven || vector > UINT32_MAX || (vector & 0x80000000u))
        return false;
    const uint32_t fields[] = {kVmcsEntryIntrInfo, kVmcsEntryErrorCode};
    const uint64_t values[] = {0, 0};
    if (!write_event_fields(&s->failed, &s->busy, ctx, write, fields, values, 2))
        return false;
    s->pending = false;
    return true;
}

bool vcpu_debug_pf_entry(struct vcpu_debug_pf *s, void *ctx, bool (*read)(void *, uint32_t, uint64_t *)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (!s->pending)
        return true;
    if (!read)
        return false;
    const uint32_t fields[] = {kVmcsEntryIntrInfo, kVmcsEntryErrorCode, kVmcsEntryInsnLen};
    const uint64_t values[] = {UINT64_C(0x80000b0e), s->error, 0};
    return match_event_fields(&s->failed, &s->busy, ctx, read, fields, values, 3);
}
