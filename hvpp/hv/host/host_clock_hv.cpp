#include "host_clock_hv.h"

namespace {

bool properties(const lhch_ops *ops, uint32_t *cpu) noexcept {
    uint32_t r[4]{};
    if (!ops || !ops->cpuid || !ops->reference || !ops->cpuid(ops->ctx, 1, r) || !(r[2] & (1u << 31)))
        return false;
    *cpu = r[1] >> 24;
    if (!ops->cpuid(ops->ctx, 0x40000000u, r) || r[0] < 0x40000003u)
        return false;
    if (!ops->cpuid(ops->ctx, 0x40000001u, r) || r[0] != 0x31237648u) /* Hv#1 */
        return false;
    if (!ops->cpuid(ops->ctx, 0x40000003u, r) || !(r[0] & 2u)) /* reference counter access */
        return false;
    return true;
}

bool read_sample(void *p, lhc_sample *out) noexcept {
    auto *c = static_cast<lhch_context *>(p);
    uint32_t cpu = 0;
    uint64_t value = 0;
    if (!c || !c->admitted || !out || !properties(&c->ops, &cpu) || cpu != c->cpu ||
        !c->ops.reference(c->ops.ctx, &value))
        return false;
    *out = lhc_sample{value, c->epoch, cpu};
    return true;
}

}  // namespace

bool lhch_admit(lhch_context *c, const lhch_ops *o, uint64_t epoch, lhcr_source *out) {
    uint32_t cpu = 0;
    uint64_t a = 0, b = 0;
    if (!c || !out || !epoch || !properties(o, &cpu) || !o->reference(o->ctx, &a) ||
        !o->reference(o->ctx, &b) || b < a)
        return false;
    *c = lhch_context{*o, cpu, epoch, true};
    /* Hyper-V time-reference count is specified in 100ns, not the TSC rate.
     * Invariant here describes the interface's fixed units while available. */
    *out = lhcr_source{
        lhc_source{UINT64_C(10000000), epoch, cpu, true, true},
        UINT64_C(600000000),
        c,
        read_sample,
    };
    return true;
}
