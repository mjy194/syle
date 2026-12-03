#include "cache.hpp"

static bool canonical(uint64_t v) {
    return (v >> 47) == 0 || (v >> 47) == 0x1ffff;
}

static bool begin(struct fwb_state *s, bool exclusive) {
    if (!exclusive || !s || s->failed)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    s->busy = true;
    return true;
}

static bool finish(struct fwb_state *s, bool ok) {
    if (!ok)
        s->failed = true;
    s->busy = false;
    return !s->failed;
}

bool syle::cache_transaction::effect(bool exclusive, void *ctx, bool (*effect)(void *),
                                     bool (*retire)(void *)) noexcept {
    auto *s = &_state;
    if (!begin(s, exclusive))
        return false;
    return finish(s, effect && retire && effect(ctx) && !s->failed && retire(ctx) && !s->failed);
}

bool syle::cache_transaction::apply(uint32_t reason, uint64_t q, uint64_t rip, unsigned length, unsigned cpl,
                                    const uint8_t *instruction, size_t available, const struct vmx_retirement *r,
                                    bool exclusive, bool admitted, void *ctx, bool (*sample)(void *),
                                    bool (*maintain)(void *), bool (*write)(void *, uint32_t, uint64_t)) noexcept {
    auto *s = &_state;
    if (!begin(s, exclusive))
        return false;
    if (!r)
        return finish(s, false);
    const uint64_t flags = r->flags, blocking = r->blocking;
    if (!vmx_quiet_retirement_valid(flags, blocking) || !admitted || reason != 54 || q || length != 2 || cpl ||
        !instruction || available < 2 || instruction[0] != 0x0f || instruction[1] != 0x09 || !canonical(rip) ||
        rip > UINT64_MAX - 2 || !canonical(rip + 2) || !sample || !maintain || !write || !sample(ctx) || s->failed ||
        !maintain(ctx) || s->failed || !sample(ctx) || s->failed ||
        !vmx_retire(flags, blocking, rip + 2, &s->failed, &s->busy, ctx, write)) {
        return finish(s, false);
    }
    return finish(s, true);
}

bool fwb_apply(struct fwb_state *s, uint32_t reason, uint64_t q, uint64_t rip, unsigned length, unsigned cpl,
               const uint8_t *instruction, size_t available, bool exclusive, bool admitted, void *ctx,
               bool (*sample)(void *), bool (*maintain)(void *), bool (*write)(void *, uint32_t, uint64_t)) {
    const struct vmx_retirement retirement = {2, 0};
    return fwb_apply_retire(s, reason, q, rip, length, cpl, instruction, available, &retirement, exclusive, admitted,
                            ctx, sample, maintain, write);
}

bool fwb_effect(fwb_state *s, bool exclusive, void *ctx, bool (*effect)(void *), bool (*retire)(void *)) {
    return s && syle::cache_transaction(*s).effect(exclusive, ctx, effect, retire);
}

bool fwb_apply_retire(fwb_state *s, uint32_t reason, uint64_t q, uint64_t rip, unsigned length, unsigned cpl,
                      const uint8_t *instruction, size_t available, const vmx_retirement *r, bool exclusive,
                      bool admitted, void *ctx, bool (*sample)(void *), bool (*maintain)(void *),
                      bool (*write)(void *, uint32_t, uint64_t)) {
    return s && syle::cache_transaction(*s).apply(reason, q, rip, length, cpl, instruction, available, r, exclusive,
                                                  admitted, ctx, sample, maintain, write);
}
