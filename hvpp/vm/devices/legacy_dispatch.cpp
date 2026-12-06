#include "legacy_dispatch.h"

#include "../legacy_disk_runtime.h"
#include "../bsp_clock.h"
#include "../../../hv/arch/x86/vmx/io_instruction.h"
#include "legacy_adapters.h"
#include "pio_adapters.h"
#include "state.h"

extern "C" {
#include "../../../hv/core/firmware_vcpu.h"
}

bool syle_legacy_dispatch_io(const syle_legacy_dispatch *io, uint64_t primary_caps, bool intercept_db, uint64_t rip,
                             uint64_t q, unsigned len, uint64_t flags) {
    uint8_t bytes[15];
    auto &cpu = *io->cpu;
    auto &dev = *io->devices;
    auto *gpr = cpu.native.gpr;
    const auto write = io->pic->write;
    const size_t n = io->uart->fetch(io->uart->ctx, rip, bytes);
    const auto port = static_cast<unsigned>(q >> 16);
    const auto tick = [&] {
        return syle_bsp_clock_sync(&cpu, io->tsc, &dev.pci.pm, io->clock) &&
               syle_legacy_tick(&dev, &cpu.firmware_apic, io->irq_line);
    };
    if (port == 0x3f8 && (q & 16))
        return io->pic->identity() && tick() &&
               syle_uart_outs(io->memory, &dev.legacy, io->uart, gpr, rip, q, len);
    if (!vmx_scalar_io_encoding(q, len, bytes, static_cast<unsigned>(n)) || !io->pic->identity() || !tick())
        return false;
    if (port == 0x80)
        return lp80_io(&dev.post, gpr, rip, 0, 30, q, len, nullptr, write);
    // Explicit unpopulated ISA serial slots: open-bus reads and ignored writes.
    if (syle_ldr_is_unpopulated_serial(port)) {
        if ((q & 7) || !write(nullptr, 0x681e, rip + len))
            return false;
        if (q & 8)
            gpr[0] = (gpr[0] & ~UINT64_C(255)) | 255;
        return true;
    }
    if (port >= 0x3f8 && port <= 0x3ff)
        return syle_uart_io(io->memory, &dev.legacy, io->uart, gpr, rip, q, len);
    if (port == 0x40 || port == 0x43)
        return lpd_pit_io(&dev.legacy, gpr, rip, q, len, dev.legacy.timer.tick, nullptr, write);
    if (!cpu.legacy_pic.active && !(q & 8) && port == 0x20 && static_cast<uint8_t>(gpr[0]) == 0x11) {
        if (!syle_pic_route(&cpu, &dev, io->pic, primary_caps, intercept_db))
            return false;
    }
    return cpu.legacy_pic.active && lpd_ports(&dev.legacy, gpr, rip, q, len, flags, nullptr, write);
}
