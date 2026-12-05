#include "legacy_dispatch.h"

#include "../legacy_disk_runtime.h"
#include "pio_adapters.h"

extern "C" {
#include "linux_port80.h"
}

bool syle_legacy_dispatch_io(const syle_legacy_dispatch *io, uint64_t primary_caps, bool intercept_db, uint64_t rip,
                             uint64_t q, unsigned len, uint64_t flags) {
    uint8_t bytes[15];
    const size_t n = io->fetch(io->ctx, rip, bytes);
    const auto port = static_cast<unsigned>(q >> 16);
    if (port == 0x3f8 && (q & 16))
        return io->irq_identity() && io->clock_sync(io->ctx) && io->tick(io->ctx) &&
               io->uart_outs(io->ctx, io->gpr, rip, q, len);
    if (!io->scalar(q, len, bytes, static_cast<unsigned>(n)) || !io->irq_identity() || !io->clock_sync(io->ctx) ||
        !io->tick(io->ctx))
        return false;
    if (port == 0x80)
        return lp80_io(io->post, io->gpr, rip, 0, 30, q, len, nullptr, io->write);
    // Explicit unpopulated ISA serial slots: open-bus reads and ignored writes.
    if (syle_ldr_is_unpopulated_serial(port)) {
        if ((q & 7) || !io->write(nullptr, 0x681e, rip + len))
            return false;
        if (q & 8)
            io->gpr[0] = (io->gpr[0] & ~UINT64_C(255)) | 255;
        return true;
    }
    if (port >= 0x3f8 && port <= 0x3ff)
        return io->uart_io(io->ctx, io->gpr, rip, q, len);
    if (port == 0x40 || port == 0x43)
        return lpd_pit_io(io->isa, io->gpr, rip, q, len, io->isa->timer.tick, nullptr, io->write);
    if (!*io->pic_active && !(q & 8) && port == 0x20 && static_cast<uint8_t>(io->gpr[0]) == 0x11) {
        if (!io->pic_route(io->ctx, primary_caps, intercept_db))
            return false;
    }
    return *io->pic_active && lpd_ports(io->isa, io->gpr, rip, q, len, flags, nullptr, io->write);
}
