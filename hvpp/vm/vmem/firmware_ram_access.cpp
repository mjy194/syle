extern "C" {
#include "../../../hv/firmware_memory.h"
}
#include "../../hv/host/page_resources.h"

namespace {

constexpr uint64_t kPageSize = UINT64_C(4096);

void copy_bytes(void *dst, const void *src, size_t n) noexcept {
    auto *a = static_cast<unsigned char *>(dst);
    const auto *b = static_cast<const unsigned char *>(src);
    while (n--)
        *a++ = *b++;
}

bool ram_copy(struct firmware_memory *m, uint64_t a, void *buffer, size_t n, bool write) noexcept {
    if (!m || !m->prepared || m->quarantined || !buffer || !fwm_ram_range(a, n))
        return false;
    auto *b = static_cast<unsigned char *>(buffer);
    while (n) {
        const unsigned off = static_cast<unsigned>(a & (kPageSize - 1));
        size_t k = static_cast<size_t>(kPageSize - off);
        if (k > n)
            k = n;
        auto *p = static_cast<unsigned char *>(hv_page_map(&m->owner, m->ram[fwm_ram_index(a)]));
        if (!p)
            return false;
        if (write)
            copy_bytes(p + off, b, k);
        else
            copy_bytes(b, p + off, k);
        a += k;
        b += k;
        n -= k;
    }
    return true;
}

}  // namespace

extern "C" bool fwm_owned_page(const struct firmware_memory *m, uint64_t p) {
    return m && hv_page_contains(m->owned_hash, FWM_HASH_BITS, p);
}

extern "C" bool fwm_read_ram(struct firmware_memory *m, uint64_t a, void *b, size_t n) {
    return ram_copy(m, a, b, n, false);
}

extern "C" bool fwm_write_ram(struct firmware_memory *m, uint64_t a, const void *b, size_t n) {
    return ram_copy(m, a, const_cast<void *>(b), n, true);
}
