#include "../../../hv/firmware_cmos_memory.h"

namespace {

constexpr bool same(const fwl_region *a, const fwl_region *b) noexcept {
    return a->base == b->base && a->size == b->size && a->kind == b->kind && a->read == b->read &&
           a->write == b->write && a->execute == b->execute;
}

}  // namespace

bool fcmi_init(fcmi_state *s, const fwl_plan *p) {
    if (!s || s->ready || s->above16_low || s->above16_high || !p || p->ram.base || p->ram.size != FWM_RAM_SIZE)
        return false;
    const fwl_request request{p->ram.size, p->code.size, p->vars.size, 32};
    fwl_plan canonical{};
    if (!fwl_plan_build(&request, &canonical) || !same(&p->ram, &canonical.ram) || !same(&p->vars, &canonical.vars) ||
        !same(&p->code, &canonical.code) || p->reset_linear != canonical.reset_linear ||
        p->reset_code_offset != canonical.reset_code_offset)
        return false;
    const uint64_t units = (p->ram.size - UINT64_C(0x1000000)) >> 16;
    *s = fcmi_state{static_cast<uint8_t>(units), static_cast<uint8_t>(units >> 8), true};
    return true;
}

bool fcmi_read(const fcmi_state *s, uint8_t index, uint8_t *out) {
    if (!s || !s->ready || !out || s->above16_low || s->above16_high != FCMI_ABOVE16_HIGH)
        return false;
    uint8_t value = 0;
    switch (index) {
        case 0x34:
            value = s->above16_low;
            break;
        case 0x35:
            value = s->above16_high;
            break;
        case 0x5b:
        case 0x5c:
        case 0x5d:
            value = static_cast<uint8_t>(FWM_HIGH_BYTES >> (16 + 8 * (index - 0x5b)));
            break;
        default:
            return false;
    }
    *out = value;
    return true;
}
