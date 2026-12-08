#include "../../../hv/firmware_layout.h"

namespace {

constexpr bool sized(uint64_t n) noexcept {
    return n && !(n & (FWL_PAGE - 1));
}

}  // namespace

bool fwl_contains(const fwl_region *r, uint64_t a, uint64_t n) {
    if (!r || !r->size || !n || r->base > UINT64_MAX - r->size || a < r->base)
        return false;
    const uint64_t off = a - r->base;
    return off < r->size && n <= r->size - off;
}

bool fwl_plan_build(const fwl_request *r, fwl_plan *out) {
    if (!r || !out || r->physical_bits < 32 || r->physical_bits > 52 || !sized(r->ram_size) || !sized(r->code_size) ||
        !sized(r->vars_size) || r->ram_size > FWL_LOW_MMIO || r->code_size > FWL_TOP ||
        r->vars_size > FWL_TOP - r->code_size)
        return false;
    const uint64_t code = FWL_TOP - r->code_size;
    const uint64_t vars = code - r->vars_size;
    /* Leave the conventional 3-4GiB window available for future MMIO.
     * Flash may occupy its high end, never low RAM or the reset vector's hole. */
    if (vars < FWL_LOW_MMIO || vars < r->ram_size)
        return false;
    const fwl_plan p{
        fwl_region{0, r->ram_size, FWL_RAM, true, true, true},
        fwl_region{vars, r->vars_size, FWL_FLASH_VARS, true, false, false},
        fwl_region{code, r->code_size, FWL_ROM_CODE, true, false, true},
        FWL_RESET,
        FWL_RESET - code,
    };
    if (!fwl_contains(&p.code, FWL_RESET, 16))
        return false;
    *out = p;
    return true;
}
