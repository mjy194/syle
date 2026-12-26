#include <cassert>
#include <cstdio>
#include <cstring>
#include "../../krnl/mem/memory.h"
#include "../../krnl/boot/second_disk.inc"

static void reservation() {
    constexpr uint64_t start = 0x18000000;
    constexpr uint64_t end = start + SYLE_BOOT_DISK_RESERVATION_BYTES;
    // Conventional frames immediately before and after two loader descriptors.
    uint64_t descriptors[][5] = {{7, start - 4096, 0, 1, 8}, {2, start, 0, disk_bytes / 4096, 8},
                                  {2, start + disk_bytes, 0, (end - start - disk_bytes) / 4096, 8},
                                  {7, end, 0, 1, 8}};
    syle_boot_info b{};
    b.magic = SYLE_BOOT_MAGIC;
    b.version = SYLE_BOOT_VERSION;
    b.size = sizeof(b);
    b.boot_services_exited = 1;
    b.descriptor_version = 1;
    b.descriptor_size = sizeof(descriptors[0]);
    b.memory_map = reinterpret_cast<uintptr_t>(descriptors);
    b.memory_map_bytes = sizeof(descriptors);
    b.map_buffer = {b.memory_map, b.memory_map_bytes};
    b.second_disk = {start, disk_bytes};
    b.second_disk_overlay = {start + disk_bytes, disk_bytes};
#ifdef SYLE_VM_POOL
    b.third_disk_overlay = {start + 2 * disk_bytes, disk_bytes};
#endif
    assert(pmm_init(&b) && second_reserved(b));
    assert(pmm_alloc_page() == start - 4096 && pmm_alloc_page() == end && !pmm_alloc_page());
    assert(!pmm_free_page(start) && !pmm_free_page(end - 4096));
#ifdef SYLE_VM_POOL
    b.third_disk_overlay.base = b.second_disk_overlay.base;
    assert(!second_reserved(b));
    b.third_disk_overlay.base = end - disk_bytes;
    --descriptors[2][3];
    assert(!second_reserved(b));
    ++descriptors[2][3];
    b.kernel_image = {end - 4096, 4096};
    assert(!second_reserved(b));
    b.kernel_image = {};
    assert(second_reserved(b));
#endif
    descriptors[2][0] = 7;
    assert(!second_reserved(b));
    descriptors[2][0] = 2;
    descriptors[2][4] |= 0x20000;
    assert(!second_reserved(b));
    descriptors[2][4] = 8;
    b.user_image_buffer = {start - 1, 2};
    assert(!second_reserved(b));
    b.user_image_buffer = {};
    --b.second_disk_overlay.base;
    assert(!second_reserved(b));
}

#ifdef SYLE_VM_POOL
static void isolation(host_block_binding &b) {
    static uint8_t overlay_c[disk_bytes];
    host_block_binding c{}, retry{};
    third.seed = second.seed;
    assert(!host_third_disk_bind(&c));
    third.overlay = overlay_c;
    assert(!host_third_disk_bind(&b) && host_third_disk_bind(&c));
    assert(host_block_take(&retry, &c));
    auto &s = retry.store;
    uint8_t data[512]{};
    assert(!s.read(b.store.ctx, 0, data) && !b.store.write(s.ctx, 0, data));
    for (uint64_t i = 0; i < disk_sectors; ++i) {
        assert(s.read(s.ctx, i, data) && data[0] == 0x5a && !data[511]);
        data[0] = 0xcc;
        assert(s.write(s.ctx, i, data));
        assert(b.store.read(b.store.ctx, i, data) && data[0] == 0xa5);
    }
    retry.pending = true;
    assert(!host_block_close(&retry) && !host_third_disk_bind(&c));
    assert(host_block_close(&b) && host_second_disk_bind(&b));
    retry.pending = false;
    assert(s.read(s.ctx, 0, data) && data[0] == 0xcc);
    assert(host_block_close(&retry) && host_third_disk_bind(&c));
    for (uint64_t i = 0; i < disk_sectors; ++i) {
        assert(c.store.read(c.store.ctx, i, data) && data[0] == 0x5a && !data[511]);
        data[0] = 0xdd;
        assert(c.store.write(c.store.ctx, i, data));
        assert(b.store.read(b.store.ctx, i, data) && data[0] == 0x5a);
    }
    assert(host_block_close(&c) && b.store.flush(b.store.ctx));
    std::puts("Pool disks: isolated writes, refused close, out-of-order retry and full reuse PASS");
}
#endif

int main() {
    reservation();
    static uint8_t seed[disk_bytes], overlay[disk_bytes];
    host_block_binding disk{}, moved{}, primary{};
    assert(!host_second_disk_bind(&disk));
    second.seed = seed;
    second.overlay = overlay;
    primary.close = [] { return true; };
    primary.store.sectors = 1;
    primary.service = [](void (*work)(void *), void *ctx) { work(ctx); return true; };
    assert(!host_second_disk_bind(&primary));
    assert(host_second_disk_bind(&disk) && !host_second_disk_bind(&moved));
    assert(host_block_take(&moved, &disk));
    auto &s = moved.store;
    assert(!moved.service && !moved.usb && s.sectors == disk_sectors);
    bool ran = false;
    auto mark = [](void *p) { *static_cast<bool *>(p) = true; };
    assert(host_block_service(&moved, mark, &ran) == HOST_BLOCK_REJECTED && !ran);
    assert(host_block_service(&primary, mark, &ran) == HOST_BLOCK_DONE && ran);
    uint8_t sector[512]{};
    assert(!s.read(s.ctx, disk_sectors, sector) && !s.write(s.ctx, UINT64_MAX, sector));
    assert(!s.read(nullptr, 0, sector) && !s.write(s.ctx, 0, nullptr));
    for (uint64_t i = 0; i < disk_sectors; ++i) {
        seed[i * 512] = 0x5a;
        overlay[i * 512] = 0xee;
        assert(s.read(s.ctx, i, sector) && sector[0] == 0x5a);
        sector[0] = 0xa5;
        sector[511] = static_cast<uint8_t>(i);
        assert(s.write(s.ctx, i, sector));
    }
    assert(host_block_close(&primary) && s.flush(s.ctx));
    for (uint64_t i = 0; i < disk_sectors; ++i) {
        assert(s.read(s.ctx, i, sector) && sector[0] == 0xa5 && sector[511] == static_cast<uint8_t>(i));
        assert(seed[i * 512] == 0x5a && !seed[i * 512 + 511]);
    }
#ifdef SYLE_VM_POOL
    isolation(moved);
#endif
    assert(host_block_close(&moved) && host_second_disk_bind(&disk));
    for (uint64_t i = 0; i < disk_sectors; ++i)
        assert(disk.store.read(disk.store.ctx, i, sector) && sector[0] == 0x5a && !sector[511]);
    assert(host_block_close(&disk));
    std::puts("Secondary disk: EFI reservation, independent binding and 131072-sector reset PASS");
}
