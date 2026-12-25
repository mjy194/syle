#include <cassert>
#include <cstdio>
#include <cstring>

#include "../../hvpp/vm/devices/virtio_blk/transport.h"

namespace {
    uint8_t ram[0x5000];
    constexpr uint32_t queue = 0x1000, avail = queue + 2048;
    constexpr uint32_t used_idx = queue + 4096 + 2;
    bool toggle_during_transfer{}, refuse_flags{};
    unsigned transfers{}, completion_reads{};

    bool admit(void *, uint64_t p, size_t n, bool) {
        return p <= sizeof ram && n <= sizeof ram - p;
    }

    bool read_mem(void *, uint64_t p, void *dst, size_t n) {
        assert(admit(nullptr, p, n, false));
        if (p == avail && n == 2) {
            assert(ram[used_idx] == ram[avail + 2]);
            ++completion_reads;
            if (refuse_flags)
                return false;
        }
        std::memcpy(dst, ram + p, n);
        return true;
    }

    bool write_mem(void *, uint64_t p, const void *src, size_t n) {
        assert(admit(nullptr, p, n, true));
        std::memcpy(ram + p, src, n);
        return true;
    }

    void put(unsigned off, uint64_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            ram[off + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}  // namespace

int main() {
    vrt disk{};
    vro_io io{nullptr, admit, read_mem, write_mem, [](void *) {}};
    vro_block_ops ops{};
    ops.sectors = 128;
    ops.read = [](void *, uint64_t, uint8_t *dst) {
        ++transfers;
        if (toggle_during_transfer) {
            // A second vCPU changes NO_INTERRUPT, then checks for completion.
            ram[avail] ^= 1u;
            assert(ram[used_idx] != ram[avail + 2]);
        }
        std::memset(dst, 0x5a, 512);
        return true;
    };
    ops.write = [](void *, uint64_t, const uint8_t *) {
        return false;
    };
    ops.flush = [](void *) {
        return true;
    };
    assert(vrt_init_rw(&disk, io, ops));
    uint32_t bar = 0xc001, command = 5;
    assert(vrt_config(&disk, 16, 4, true, &bar) && vrt_config(&disk, 4, 2, true, &command));
    auto out = [&](unsigned off, unsigned width, uint32_t v) {
        assert(vrt_io(&disk, 0xc000 + off, width, true, &v));
    };
    auto isr = [&] {
        uint32_t v{};
        assert(vrt_io(&disk, 0xc013, 1, false, &v));
        return v;
    };
    out(18, 1, 3);
    out(8, 4, 1);
    out(18, 1, 7);
    auto desc = [](unsigned i, uint64_t addr, unsigned len, unsigned flags) {
        unsigned off = queue + i * 16;
        put(off, addr, 8);
        put(off + 8, len, 4);
        put(off + 12, flags, 2);
        put(off + 14, i + 1, 2);
    };
    desc(0, 0x3000, 16, 1);
    desc(1, 0x3200, 512, 3);
    desc(2, 0x3400, 1, 2);
    auto submit = [&](bool poll) {
        ram[avail] = poll;
        ++ram[avail + 2];
        ram[0x3400] = 0xff;
        out(16, 2, 0);
        assert(ram[0x3400] == 0 && ram[0x3200] == 0x5a && ram[0x2002] == ram[avail + 2]);
    };
    submit(true);
    assert(isr() == 0);
    submit(false);
    submit(true);
    assert(isr() == 1 && isr() == 0);
    submit(false);
    assert(isr() == 1 && isr() == 0);
    toggle_during_transfer = true;
    submit(true); // Polling -> waiting for an interrupt.
    assert(isr() == 1 && isr() == 0);
    submit(false); // Interrupts -> polling.
    assert(isr() == 0);
    submit(true);
    submit(false);
    assert(isr() == 1 && isr() == 0);
    assert(completion_reads == transfers);

    // A fault reading flags after publication must not replay the block I/O.
    refuse_flags = true;
    const auto before = transfers;
    ++ram[avail + 2];
    uint32_t kick = 0;
    assert(!vrt_io(&disk, 0xc010, 2, true, &kick));
    assert(disk.failed && disk.backend.failed && ram[used_idx] == ram[avail + 2]);
    assert(vro_poll(&disk.backend) == -1 && transfers == before + 1 && completion_reads == transfers);
    std::puts("virtio-blk NO_INTERRUPT transitions, pending IRQ, ISR and post-publication failure PASS");
}
