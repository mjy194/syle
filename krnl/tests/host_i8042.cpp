#include <cassert>
#include <cstdint>
#include <cstdio>

#include "../devices/host_i8042_policy.hpp"

namespace {
    unsigned polls{}, busy{}, outputs{};

    uint8_t status() noexcept {
        return polls++ < busy ? 2u : 0u;
    }

    void output(uint16_t port, uint8_t value) noexcept {
        assert(port == 0x60u && value == 0xf4u);
        ++outputs;
    }
}  // namespace

int main() {
    busy = 100000u;
    assert(!krnl::io::detail::i8042_write_when_ready(0x60u, 0xf4u, status, output));
    assert(polls == 100000u && outputs == 0u);

    polls = 0u;
    busy = 99999u;
    assert(krnl::io::detail::i8042_write_when_ready(0x60u, 0xf4u, status, output));
    assert(polls == 100000u && outputs == 1u);

    polls = 0u;
    busy = 0u;
    assert(krnl::io::detail::i8042_write_when_ready(0x60u, 0xf4u, status, output));
    assert(polls == 1u && outputs == 2u);
    std::puts("i8042: busy timeout emits nothing, final ready sample and immediate output PASS");
}
