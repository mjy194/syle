#include "../../hv/abi/hw_field.h"
extern "C" {
#include "pci_serial.h"
}

namespace {

    constexpr bool canonical(uint64_t x) noexcept {
        return (x >> 47) == 0u || (x >> 47) == 0x1ffffu;
    }

    bool available_state(fcon_state *s) noexcept {
        if (!s)
            return false;
        if (s->busy) {
            s->failed = true;
            return false;
        }
        return !s->failed;
    }

}  // namespace

extern "C" {

bool fcon_config(struct fcon_state *s, unsigned off, unsigned width, bool input, uint64_t *v) {
    if (!available_state(s) || !v || (width != 1u && width != 2u && width != 4u) || (off & (width - 1u)) ||
        off >= 256u || width > 256u - off)
        return false;
    fcon_state n = *s;
    uint32_t value = 0;
    const uint8_t hdr[16] = {0x36, 0x1b, 0x02, 0x00, n.command, 0, 0, 0, 0, 2, 0, 7, 0, 0, 0, 0};
    if (input) {
        for (unsigned i = 0; i < width; ++i) {
            const unsigned p = off + i;
            uint8_t b = 0;
            if (p < 16u)
                b = hdr[p];
            else if (p >= 16u && p < 20u)
                b = static_cast<uint8_t>((n.probe ? 0xfffffff9u : (n.bar | 1u)) >> ((p - 16u) * 8u));
            value |= static_cast<uint32_t>(b) << (i * 8u);
        }
    } else if (off == 16u && width == 4u) {
        n.probe = static_cast<uint32_t>(*v) == UINT32_MAX;
        if (!n.probe)
            n.bar = static_cast<uint32_t>(*v) & 0xfff8u;
    } else if (off >= 4u && off + width <= 6u) {
        if (off == 4u)
            n.command = static_cast<uint8_t>(*v) & 1u;
    }
    if (input) {
        const uint64_t mask = (width == 4u) ? UINT64_C(0xffffffff) : (UINT64_C(1) << (width * 8u)) - 1u;
        *v = (width == 4u) ? value : ((*v & ~mask) | value);
    }
    *s = n;
    return true;
}

bool fcon_config_commit(struct fcon_state *s, unsigned off, unsigned width, bool input, uint64_t *rax, uint64_t rip,
                        unsigned len, void *x, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!available_state(s) || !rax || !write || !len || len > 3u || !canonical(rip) || rip > UINT64_MAX - len ||
        !canonical(rip + len))
        return false;
    fcon_state next = *s;
    uint64_t value = *rax;
    if (!fcon_config(&next, off, width, input, &value))
        return false;
    s->busy = true;
    if (!write(x, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + len) || s->failed || !s->busy) {
        s->failed = true;
        s->busy = false;
        return false;
    }
    *s = next;
    *rax = value;
    return true;
}

bool fcon_port(const struct fcon_state *s, uint16_t p) {
    return s && !s->failed && (s->command & 1u) && !s->probe && s->bar && p >= s->bar &&
           static_cast<uint32_t>(p) - s->bar < 8u;
}

bool fcon_io(struct fcon_state *s, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const uint8_t *b,
             size_t available, void *x, bool (*write)(void *, uint32_t, uint64_t), bool *emit, uint8_t *byte) {
    if (!available_state(s))
        return false;
    const uint16_t port = static_cast<uint16_t>(q >> 16);
    const bool input = (q & 8u) != 0u;
    if (!g || !write || !emit || !byte || !canonical(rip) || rip > UINT64_MAX - len || !canonical(rip + len) ||
        (q & ~UINT64_C(0xffff0008)) || len != 1u || !b || available < 1u || b[0] != (input ? 0xecu : 0xeeu) ||
        static_cast<uint16_t>(g[3]) != port || !fcon_port(s, port))
        return false;
    fcon_state n = *s;
    uint8_t value = static_cast<uint8_t>(g[0]);
    uint8_t tx = 0;
    const unsigned reg = port - n.bar;
    if (!input && reg == 1u && !(n.uart.lcr & 128u) && value)
        return false;
    if (!linux_uart_access(&n.uart, reg, !input, &value))
        return false;
    const bool emitted = linux_uart_drain(&n.uart, &tx);
    s->busy = true;
    if (!write(x, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + len) || s->failed || !s->busy) {
        s->failed = true;
        s->busy = false;
        return false;
    }
    if (input) {
        g[0] = (g[0] & ~UINT64_C(255)) | value;
        n.reads++;
    } else {
        n.writes++;
    }
    *s = n;
    *emit = emitted;
    *byte = tx;
    return true;
}

bool fcon_receive(struct fcon_state *s, uint8_t b) {
    if (!available_state(s) || s->uart.rc >= ((s->uart.fcr & 1u) ? 16u : 1u) || (s->uart.mcr & 16u))
        return false;
    bool accepted = false;
    if (!linux_uart_receive(&s->uart, b, &accepted) || !accepted)
        return false;
    s->received++;
    return true;
}

}  // extern "C"
