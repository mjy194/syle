#include "../../../hv/firmware_ramfb.h"
#include "ramfb_config.h"

namespace {

constexpr uint32_t be32(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

constexpr uint64_t be64(const uint8_t *p) noexcept {
    return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4);
}

constexpr uint32_t swap32(uint32_t v) noexcept {
    return __builtin_bswap32(v);
}

constexpr bool overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t k) noexcept {
    return a <= b ? b - a < n : a - b < k;
}

}  // namespace

bool frfb_io(frfb_state *s, ffc_state *f, uint16_t port, unsigned width, bool input, uint64_t *rax, void *ctx,
             bool (*read)(void *, uint64_t, void *, unsigned),
             bool (*write)(void *, uint64_t, const void *, unsigned), bool (*owned)(void *, uint64_t, uint64_t)) {
    if (!s || !f || !f->ready || !rax || width != 4 || (port != 0x514 && port != 0x518) || !read || !write || !owned)
        return false;
    if (input) {
        *rax = port == 0x514 ? UINT64_C(0x554d4551) : UINT64_C(0x47464320);
        return true;
    }
    if (port == 0x514) {
        s->address_high = swap32(static_cast<uint32_t>(*rax));
        return true;
    }
    const uint64_t desc = (static_cast<uint64_t>(s->address_high) << 32) | swap32(static_cast<uint32_t>(*rax));
    uint8_t d[16]{}, b[64]{};
    if (!owned(ctx, desc, 16) || !read(ctx, desc, d, 16))
        return false;
    const uint32_t ctl = be32(d), n = be32(d + 4);
    const uint64_t target = be64(d + 8);
    const unsigned op = ctl & 0xffffu;
    if ((op & ~30u) || ((op & 2u) != 0) + ((op & 4u) != 0) + ((op & 16u) != 0) != 1)
        return false;
    if (op & 8u) {
        uint64_t key = ctl >> 16;
        if (!ffc_io(f, 0x510, 2, false, &key))
            return false;
    } else if (ctl >> 16) {
        return false;
    }
    bool table_read = (op & 2u) && f->cpu_count_le[0] > 1 &&
                      (f->selector == 0x19 || f->selector == 0x21 || f->selector == 0x22);
    unsigned limit = f->selector == 0x21 ? FFC_ACPI_BYTES(f->cpu_count_le[0]) : 384u;
    if (f->acpi_profile == SYLE_ACPI_PROFILE_FULL_PC) {
        limit = ffc_windows_table_limit(f);
        table_read = (op & 2u) && limit != 0;
    }
    if (n > sizeof(b) && (!table_read || n > limit))
        return false;
    if ((op & 4u) == 0 && n && (!owned(ctx, target, n) || overlap(desc, 16, target, n)))
        return false;
    if (op & 2u) {
        for (unsigned done = 0; done < n;) {
            unsigned count = n - done;
            const unsigned page_left = 4096u - static_cast<unsigned>((target + done) & 4095u);
            if (count > sizeof(b))
                count = sizeof(b);
            if (table_read && count > page_left)
                count = page_left;
            for (unsigned i = 0; i < count; ++i) {
                uint64_t v = 0;
                if (!ffc_io(f, 0x511, 1, true, &v))
                    return false;
                b[i] = static_cast<uint8_t>(v);
            }
            if (!write(ctx, target + done, b, count))
                return false;
            done += count;
        }
    } else if (op & 4u) {
        for (unsigned i = 0; i < n; ++i) {
            uint64_t v = 0;
            if (!ffc_io(f, 0x511, 1, true, &v))
                return false;
        }
    } else {
        ramfb_config c{};
        if (f->selector != 0x20 || f->cursor || n != 28 || !read(ctx, target, b, n) ||
            !ramfb_parse(b, n, 0, FWM_RAM_SIZE, &c) || (c.address & 3u) || !owned(ctx, c.address, c.span) ||
            overlap(c.address, c.span, desc, 16) || overlap(c.address, c.span, target, n))
            return false;
        s->config = c;
        s->active = true;
        s->configurations++;
        f->cursor = n;
    }
    static constexpr uint8_t done[4] = {0, 0, 0, 0};
    if (!write(ctx, desc, done, 4))
        return false;
    s->address_high = 0;
    s->transfers++;
    return true;
}

// --- Folded from ramfb_config.cpp ---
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
