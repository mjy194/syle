// Included by the kernel entry after the loader and memory types are visible.
#include "second_disk.h"

namespace {
    constexpr uint64_t disk_bytes = SYLE_BOOT_SECOND_DISK_BYTES;
    constexpr uint64_t disk_sectors = disk_bytes / 512;
    struct second_storage {
        const uint8_t *seed;
        uint8_t *overlay;
        uint8_t dirty[disk_sectors / 8];
        bool bound;
    };
    constinit second_storage second{};

    // PMM initialization has already checked descriptor extent arithmetic and
    // non-overlap. Require full coverage by writable WB EfiLoaderData (type 2),
    // never EFI conventional memory or an alias of another boot allocation.
    bool second_reserved(const syle_boot_info &b) noexcept {
        constexpr uint64_t bytes = 2 * disk_bytes;
        const uint64_t start = b.second_disk.base;
        if (b.size != sizeof(b) || start < 0x100000 || start % 4096 || start > (UINT64_C(1) << 32) - bytes ||
            b.second_disk.size != disk_bytes || b.second_disk_overlay.base != start + disk_bytes ||
            b.second_disk_overlay.size != disk_bytes) return false;
        const uint64_t end = start + bytes;
        const syle_range used[] = {b.kernel_image, b.user_image_buffer, b.image, b.map_buffer, b.ap_trampoline,
                                   {reinterpret_cast<uintptr_t>(&b), sizeof(b)}, {b.framebuffer.base, b.framebuffer.size}};
        for (const auto &r : used)
            if (r.size && r.base < end && (r.base >= start || r.size > start - r.base)) return false;
        uint64_t covered = 0;
        for (uint64_t off = 0; off < b.memory_map_bytes; off += b.descriptor_size) {
            const auto *d = reinterpret_cast<const uint8_t *>(b.memory_map + off);
            uint32_t type;
            uint64_t base, pages, attributes;
            __builtin_memcpy(&type, d, 4);
            __builtin_memcpy(&base, d + 8, 8);
            __builtin_memcpy(&pages, d + 24, 8);
            __builtin_memcpy(&attributes, d + 32, 8);
            const uint64_t limit = base + pages * 4096;
            if (limit <= start || base >= end) continue;
            if (type != 2 || !(attributes & 8) || (attributes & UINT64_C(0x8000000000023000))) return false;
            covered += (limit < end ? limit : end) - (base > start ? base : start);
        }
        return covered == bytes;
    }

    bool second_read(void *ctx, uint64_t lba, uint8_t *data) {
        if (ctx != &second || !second.bound || !data || lba >= disk_sectors) return false;
        const bool written = second.dirty[lba / 8] & (1u << (lba % 8));
        __builtin_memcpy(data, (written ? second.overlay : second.seed) + lba * 512, 512);
        return true;
    }
    bool second_write(void *ctx, uint64_t lba, const uint8_t *data) {
        if (ctx != &second || !second.bound || !data || lba >= disk_sectors) return false;
        __builtin_memcpy(second.overlay + lba * 512, data, 512);
        second.dirty[lba / 8] |= 1u << (lba % 8);
        return true;
    }
    bool second_flush(void *ctx) { return ctx == &second && second.bound; }
    bool second_close() {
        if (!second.bound) return false;
        second.bound = false;
        return true;
    }
}

extern "C" bool host_second_disk_bind(host_block_binding *out) {
    if (!out || out->close || out->store.sectors || out->pending || out->servicing ||
        !second.seed || !second.overlay || second.bound) return false;
    // A new lifetime cannot read stale sectors, including the first bind when
    // the reserved overlay can contain uninitialized firmware data.
    __builtin_memset(second.dirty, 0, sizeof(second.dirty));
    second.bound = true;
    *out = {};
    out->store = {&second, disk_sectors, second_read, second_write, second_flush, nullptr};
    out->close = second_close;
    return true;
}
