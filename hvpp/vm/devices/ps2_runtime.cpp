#include "ps2_runtime.h"

#include "../../../include/syle/host_i8042.h"
#include "../../../include/syle/host_pointer.h"
#include "ioapic_state.h"
#include "ps2_controller.h"

bool syle_ps2_pointer_motion(ps2_motion *motion, bool (*read)(host_pointer_sample *)) {
    host_pointer_sample sample;
    if (!read(&sample))
        return false;
    *motion = {sample.buttons, sample.dx, -static_cast<int>(sample.dy)};
    return true;
}

bool syle_ps2_runtime_poll(ps2_controller_state *s, const ps2_controller_ops *ops, uint64_t reference, bool observe,
                           const routed_ioapic_state *ioapic, void *ctx, bool (*set_irq)(void *, unsigned, bool)) {
    uint8_t levels;
    if (!ps2_controller_poll(s, ops, reference, 10000, observe, &levels))
        return true;
    for (unsigned device = 0; device < 2; ++device) {
        const unsigned pin = device ? 12 : 1;
        const bool masked = ioapic && (ioapic->io.pins[pin].low & 0x10000u) != 0;
        if (!set_irq(ctx, pin, (levels & (1u << device)) && !masked))
            return false;
    }
    return true;
}

bool syle_ps2_runtime_io(ps2_controller_state *s, const ps2_controller_ops *ops, uint64_t reference, bool observe,
                         uint64_t *gpr, uint64_t rip, uint64_t q, unsigned len, bool (*write)(unsigned, uint64_t)) {
    const auto port = static_cast<unsigned>(q >> 16);
    auto value = static_cast<uint8_t>(gpr[0]);
    if ((port != 0x60 && port != 0x64) || (q & 0xffb7) || !len || len > 3 || rip > UINT64_MAX - len)
        return false;
    if (!ps2_controller_access(s, ops, port, (q & 8) != 0, &value, reference, observe))
        return false;
    if (q & 8)
        gpr[0] = (gpr[0] & ~UINT64_C(255)) | value;
    return write(0x681e, rip + len);
}

namespace {
    uint8_t ps2_host_read_cb(void *, uint16_t port) { return syle_ps2_host_in(port); }
    bool ps2_host_write_cb(void *, uint16_t port, uint8_t value) { return syle_ps2_host_out(port, value); }
    bool ps2_host_pointer_present_cb(void *) { return host_pointer_present(); }
    bool ps2_host_pointer_read_cb(void *, ps2_motion *motion) {
        return syle_ps2_pointer_motion(motion, host_pointer_read);
    }
}  // namespace

uint8_t syle_ps2_host_in(uint16_t port) {
    return port == 0x64 ? host_i8042_status() : host_i8042_read_data();
}

bool syle_ps2_host_out(uint16_t port, uint8_t value) {
    return port == 0x64 ? host_i8042_write_command(value) : host_i8042_write_data(value);
}

ps2_controller_ops syle_ps2_host_ops(void *clear_ctx, bool (*clear_irqs)(void *)) {
    return {clear_ctx, ps2_host_read_cb, ps2_host_write_cb, ps2_host_pointer_present_cb, ps2_host_pointer_read_cb,
            clear_irqs};
}
