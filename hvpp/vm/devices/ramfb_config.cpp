extern "C" {
#include "ramfb_config.h"
}

namespace {

    constexpr uint32_t be32(const uint8_t *p) noexcept {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8) | p[3];
    }

    constexpr uint64_t be64(const uint8_t *p) noexcept {
        return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4);
    }

}  // namespace

extern "C" bool ramfb_parse(const uint8_t *p, size_t n, uint64_t base, uint64_t size, struct ramfb_config *out) {
    if (!p || !out || n != 28u || !size || base > UINT64_MAX - size)
        return false;
    ramfb_config c{};
    c.address = be64(p);
    c.width = be32(p + 16);
    c.height = be32(p + 20);
    c.stride = be32(p + 24);
    if (be32(p + 8) != UINT32_C(0x34325258) || be32(p + 12) || c.width < 16u || c.width > 1024u || c.height < 16u ||
        c.height > 768u)
        return false;
    const uint64_t row = static_cast<uint64_t>(c.width) * 4u;
    const uint64_t rows = static_cast<uint64_t>(c.height) - 1u;
    if (c.stride < row || rows > (UINT64_MAX - row) / c.stride)
        return false;
    c.span = rows * c.stride + row;
    if (c.address < base || c.address - base >= size || c.span > size - (c.address - base))
        return false;
    *out = c;
    return true;
}
