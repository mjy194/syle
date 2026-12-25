#include "../../include/syle/host_i8042.h"

#include "host_i8042_policy.hpp"

namespace {

    uint8_t read_port(uint16_t port) noexcept {
        uint8_t value = 0u;
        __asm__ volatile("inb %w1,%0" : "=a"(value) : "Nd"(port));
        return value;
    }

    void write_port_raw(uint16_t port, uint8_t value) noexcept {
        __asm__ volatile("outb %0,%w1" : : "a"(value), "Nd"(port));
    }

}  // namespace

extern "C" uint8_t host_i8042_status(void) {
    return read_port(0x64u);
}

extern "C" uint8_t host_i8042_read_data(void) {
    return read_port(0x60u);
}

extern "C" bool host_i8042_write_command(uint8_t value) {
    return krnl::io::detail::i8042_write_when_ready(
        0x64u, value,
        [] {
            return host_i8042_status();
        },
        [](uint16_t port, uint8_t byte) {
            write_port_raw(port, byte);
        });
}

extern "C" bool host_i8042_write_data(uint8_t value) {
    return krnl::io::detail::i8042_write_when_ready(
        0x60u, value,
        [] {
            return host_i8042_status();
        },
        [](uint16_t port, uint8_t byte) {
            write_port_raw(port, byte);
        });
}
