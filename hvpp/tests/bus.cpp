#include "../vm/bus.hpp"
#include "../vm/bus_binding.hpp"
#include "../vm/bus_legacy.h"

#include <cassert>
#include <type_traits>

namespace {

    using syle::vm_detail::bus_binding;
    enum route { none, port, apic_reg, hpet, bar, virtual_pci, physical_pci, irq, clock };
    struct fixture {
            route last{};
            unsigned calls{};
            uint64_t address{}, now{};
            uint8_t dev{}, width{};
            bool write{}, reject{};
    };

    fixture &state(const bus_binding &b) {
        return *static_cast<fixture *>(b.context);
    }

    template<route r>
    bool access(const bus_binding &b, uint64_t addr, uint8_t w, bool write, uint64_t &value) noexcept {
        auto &s = state(b);
        ++s.calls;
        s.last = r;
        s.address = addr;
        s.width = w;
        s.write = write;
        value = 0xa5;
        return !s.reject;
    }

    template<route r>
    bool config(const bus_binding &b, uint8_t dev, uint16_t off, uint8_t w, bool write, uint64_t &v) noexcept {
        state(b).dev = dev;
        return access<r>(b, off, w, write, v);
    }

}  // namespace

int main() {
    static_assert(!std::is_copy_constructible_v<syle::bus>);
    static_assert(!std::is_copy_assignable_v<syle::bus>);
    syle::bus b;
    uint64_t val = 0x1234;
    uint8_t vec = 1, dest = 2;
    assert(!b.pio(0x70, 1, true, val) && val == 0x1234);
    assert(!b.mmio(0xfed00000, 4, false, val));
    assert(!b.pci_cfg(3, 0, 4, false, val));
    assert(!b.poll_irq(vec, dest) && vec == 1 && dest == 2);
    b.tick(10);

    fixture f{};
    bool failed{};
    const bus_binding binding{
        .context = &f,
        .port_access = access<port>,
        .ioapic = access<apic_reg>,
        .hpet = access<hpet>,
        .passthrough = access<bar>,
        .claims_mmio = [](const bus_binding &, uint64_t addr) noexcept {
            return addr == 0x80000000 || addr == 0xfed00010;
        },
        .claims_pci = [](const bus_binding &, uint8_t dev) noexcept { return dev == 7; },
        .virtual_cfg = config<virtual_pci>,
        .physical_cfg = config<physical_pci>,
        .peek_irq = [](const bus_binding &b, uint8_t &v, uint8_t &d) noexcept {
            auto &s = state(b);
            ++s.calls;
            s.last = irq;
            v = 0x33;
            d = 3;
            return !s.reject;
        },
        .advance = [](const bus_binding &b, uint64_t now) noexcept {
            auto &s = state(b);
            ++s.calls;
            s.last = clock;
            s.now = now;
            return !s.reject;
        },
        .tick_failed = &failed,
    };
    binding.bind(b);
    assert(b.pio(0x70, 1, true, val) && f.last == port && f.address == 0x70 && f.width == 1 && f.write);
    assert(b.pio(0xcf8, 4, false, val) && f.address == 0xcf8 && !f.write && val == 0xa5);
    const auto pio_calls = f.calls;
    assert(!b.pio(0xffff, 2, false, val) && !b.pio(0x70, 8, false, val) && f.calls == pio_calls);

    assert(b.mmio(0xfec00010, 4, false, val) && f.last == apic_reg);
    assert(b.mmio(0xfed00020, 8, true, val) && f.last == hpet && f.width == 8);
    assert(b.mmio(0xfed00010, 4, false, val) && f.last == bar);
    assert(b.mmio(0x80000000, 4, true, val) && f.last == bar && f.write);
    const auto mmio_calls = f.calls;
    assert(!b.mmio(UINT64_MAX, 4, false, val) && !b.mmio(0xfec00010, 2, true, val) &&
           !b.mmio(0x40000000, 4, true, val) && f.calls == mmio_calls);

    assert(b.pci_cfg(3, 4, 2, true, val) && f.last == virtual_pci && f.dev == 3 && f.address == 4);
    assert(b.pci_cfg(7, 0, 4, false, val) && f.last == physical_pci && f.dev == 7);
    const auto pci_calls = f.calls;
    assert(!b.pci_cfg(32, 0, 4, false, val) && !b.pci_cfg(7, 4096, 1, false, val) &&
           !b.pci_cfg(7, 1, 2, false, val) && f.calls == pci_calls);
    f.reject = true;
    val = 0x1234;
    assert(!b.pci_cfg(7, 0, 4, false, val) && f.last == physical_pci && f.calls == pci_calls + 1 && val == 0x1234);
    assert(!b.pio(0x71, 1, false, val) && val == 0x1234);
    assert(!b.mmio(0xfed00010, 4, false, val) && f.last == bar && val == 0x1234);
    assert(!b.poll_irq(vec, dest) && vec == 1 && dest == 2);

    f.reject = false;
    assert(b.poll_irq(vec, dest) && vec == 0x33 && dest == 3);
    b.tick(100);
    assert(f.last == clock && f.now == 100 && !failed);
    f.reject = true;
    b.tick(150);
    assert(f.now == 150 && failed);
    const auto fault_calls = f.calls;
    f.reject = false;
    b.tick(200);
    assert(!b.poll_irq(vec, dest) && f.calls == fault_calls && f.now == 150);

    // Exercise the bridge used by trapped PCI BAR operations, with writes and reads.
    const auto pt = [](void *ctx, uint64_t addr, unsigned w, bool io, bool write, uint64_t *v) {
        auto &out = *static_cast<fixture *>(ctx);
        ++out.calls;
        out.address = addr;
        out.width = w;
        out.last = io ? port : bar;
        out.write = write;
        *v = 0x9abc;
        return !out.reject;
    };
    assert(syle_bus_passthrough(&f, pt, 0x200, 2, true, false, &val));
    assert(f.address == 0x200 && f.width == 2 && f.last == port && val == 0x9abc);
    assert(syle_bus_passthrough(&f, pt, 0x90000000, 8, false, true, &val) && f.last == bar && f.write);
    f.reject = true;
    val = 0x1234;
    assert(!syle_bus_passthrough(&f, pt, 0x90000000, 8, false, false, &val) && val == 0x1234);
}
