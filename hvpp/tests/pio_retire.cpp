#include "../vm/devices/pio_retire.hpp"

#include <cassert>
#include <cstdio>

#include "../support/tx_guard.hpp"

using namespace syle::vm_devices;

struct device {
        unsigned accesses{};
        uint8_t value{0x42};
};

int main() {
    bool busy = false, failed = false;
    {
        syle::detail::tx_guard guard(busy, failed);
        assert(guard.admitted() && busy);
        guard.commit();
    }
    assert(!busy && !failed);
    {
        syle::detail::tx_guard guard(busy, failed);
        assert(guard.admitted());
    }
    assert(!busy && failed);
    failed = false;
    {
        syle::detail::tx_guard outer(busy, failed);
        {
            syle::detail::tx_guard inner(busy, failed);
            assert(!inner.admitted() && busy && failed);
        }
        assert(busy);
        outer.commit();
    }
    assert(!busy && failed);
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        device d;
        bool poisoned = false;
        uint64_t rax = 0x12345678, rip = 0x1000;
        unsigned writes = 0;
        pio_exit ex{rip, (uint64_t(0x3f8) << 16) | 8, 1, 0, 30};
        if (scenario == 1)
            ex.qualification |= 16;  // String I/O is outside this helper.
        const auto result = retire_pio_byte(
            d, poisoned, rax, 0x3f8, ex, false,
            [&](device &staged, const pio_decoded &request, uint8_t &value) {
                assert(request.port == 0x3f8 && !request.write);
                ++staged.accesses;
                value = staged.value;
                if (scenario == 4)
                    poisoned = true;
                return scenario != 2;
            },
            [&](uint64_t next) {
                ++writes;
                rip = next;
                if (scenario == 5)
                    poisoned = true;
                return scenario != 3;
            });
        if (!scenario)
            assert(result == io_tx_status::committed && d.accesses == 1 && rax == 0x12345642 && rip == 0x1001);
        else {
            assert(!d.accesses && rax == 0x12345678);
            assert(result == (scenario < 3 ? io_tx_status::rejected : io_tx_status::fatal));
            assert(writes == unsigned(scenario == 3 || scenario == 5));
        }
    }
    pio_decoded decoded{77, false, false};
    assert(!decode_pio_byte({0x7fffffffffff, 0x800048, 2, 0, 30}, 0, true, decoded) && decoded.port == 77);
    assert(decode_pio_byte({0x1000, 0x800040, 2, 0, 30}, 0, true, decoded) && decoded.port == 0x80 && decoded.write &&
           decoded.immediate);
    assert(!decode_pio_byte({0x1000, 0x800040, 2, 0, 30}, 0, false, decoded));
    std::puts("PIO retirement: staged publication, qualification rejection, partial commit and sticky failure PASS");
}
