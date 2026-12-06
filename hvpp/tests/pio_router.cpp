#include "../vm/devices/pio_router.h"
#include "../vm/devices/legacy_adapters.h"
#include "../vm/devices/state.h"
#include "../vm/uefi_exits.h"
extern "C" {
#include "../../hv/core/firmware_vcpu.h"
}

#include <cassert>
#include <cstdio>
#include <initializer_list>

struct fixture {
        uint64_t g[15]{}, cs{}, vector{};
        unsigned reads{}, fail_read{}, fetches{}, deliveries{}, scalars{};
        bool good{true}, scalar_ok{true}, pass{}, disk{};
        vm_pio_device delivered{VM_PIO_PCI_PM};

        static bool read(void *raw, uint32_t field, uint64_t *v) {
            auto &f = *static_cast<fixture *>(raw);
            if (++f.reads == f.fail_read)
                return false;
            *v = field == 0x0802 ? f.cs : field == 0x4408 ? f.vector : 0;
            return true;
        }

        static size_t fetch(void *raw, uint64_t ip, uint8_t *bytes) {
            auto &f = *static_cast<fixture *>(raw);
            assert(ip == 0x1000);
            ++f.fetches;
            bytes[0] = 0xec;
            return 1;
        }

        static bool scalar(void *raw, uint64_t, uint64_t, const uint8_t *bytes, size_t n) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.scalars;
            assert(bytes[0] == 0xec && n == 1);
            return f.scalar_ok;
        }

        static bool passthrough(void *raw, unsigned) {
            return static_cast<fixture *>(raw)->pass;
        }

        static bool disk_port(void *raw, unsigned) {
            return static_cast<fixture *>(raw)->disk;
        }

        static bool device(void *raw, vm_pio_device d, const vm_pio_request *r) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.deliveries;
            f.delivered = d;
            assert(r->instruction->gpr == f.g);
            return f.good;
        }

        cpu_instruction instruction(unsigned port) {
            return {g, 0x1000, 1, uint64_t(port) << 16, 30, 0};
        }

        cpu_instruction_io io() {
            return {this, read, nullptr, nullptr};
        }

        vm_pio_binding binding() {
            vm_pio_binding b{};
            b.context = this;
            b.reset = b.ps2 = b.pit2 = b.rtc = b.passthrough = b.legacy_pic = true;
            b.fetch = fetch;
            b.scalar = scalar;
            b.passthrough_port = passthrough;
            b.disk_port = disk_port;
            b.device = device;
            return b;
        }
};

bool syle_uart_io(firmware_memory *, lpd_domain *isa, const struct syle_uart_io *uart,
                  uint64_t *gpr, uint64_t rip, uint64_t q, unsigned len) {
    auto &f = *static_cast<fixture *>(uart->ctx);
    assert(isa && q == 0x3f80000 && rip == 0x1000 && len == 1 && gpr == f.g);
    ++f.deliveries;
    return false;  // A device failure must not fall back to a second dispatch.
}

static const vm_device_state *tick_dev;
static const fct_state *tick_clock;
static unsigned ticks;
static bool irq(ioapic *, unsigned, bool) { return true; }
bool syle_legacy_tick(vm_device_state *dev, const fct_state *clock, syle_legacy_irq_line line) {
    assert(dev == tick_dev && clock == tick_clock && line == irq);
    ++ticks;
    return false;
}

int main() {
    struct route {
            unsigned port;
            vm_pio_device device;
    };

    const route routes[] = {{0xcf9, VM_PIO_RESET},  {0x60, VM_PIO_PS2},   {0x61, VM_PIO_PIT2},
                            {0x70, VM_PIO_RTC},     {0x22, VM_PIO_IMCR},  {0x80, VM_PIO_POST},
                            {0x20, VM_PIO_PIC},     {0x3f8, VM_PIO_UART}, {0xcfb, VM_PIO_CONFIG_PROBE},
                            {0xb004, VM_PIO_PCI_PM}};
    for (auto r : routes) {
        fixture f;
        auto i = f.instruction(r.port);
        auto io = f.io();
        auto b = f.binding();
        assert(vm_pio_route(&i, &io, &b) && f.deliveries == 1 && f.delivered == r.device);
    }
    for (bool enabled : {false, true}) {
        fixture f;
        f.g[0] = 0xfe;
        auto i = f.instruction(0x64);
        auto io = f.io();
        auto b = f.binding();
        b.reset = enabled;
        assert(vm_pio_route(&i, &io, &b) && f.delivered == (enabled ? VM_PIO_RESET : VM_PIO_PS2) && !f.fetches);
    }
    {
        fixture f;
        auto i = f.instruction(0x3f8);
        i.qualification |= 16;
        auto io = f.io();
        auto b = f.binding();
        assert(vm_pio_route(&i, &io, &b) && f.delivered == VM_PIO_UART_STRING && !f.scalars);
    }
    for (bool pass : {false, true}) {
        fixture f;
        f.pass = pass;
        f.disk = true;
        auto i = f.instruction(0x500);
        auto io = f.io();
        auto b = f.binding();
        assert(vm_pio_route(&i, &io, &b) && f.delivered == (pass ? VM_PIO_PASSTHROUGH : VM_PIO_DISK));
    }
    for (auto device : {VM_PIO_DISK_CONFIG, VM_PIO_CONSOLE_CONFIG, VM_PIO_PASSTHROUGH_CONFIG}) {
        fixture f;
        auto i = f.instruction(0xcfc);
        auto io = f.io();
        auto b = f.binding();
        vm_pio_pci_route mapping{0x8000d800, device};
        b.pci_routes = &mapping;
        b.pci_route_count = 1;
        b.pci_address = 0x8000d812;
        assert(vm_pio_route(&i, &io, &b) && f.delivered == device);
    }
    for (unsigned fail = 1; fail <= 5; ++fail) {
        fixture f;
        f.fail_read = fail;
        auto i = f.instruction(0x70);
        auto io = f.io();
        auto b = f.binding();
        assert(!vm_pio_route(&i, &io, &b) && !f.deliveries);
    }
    for (unsigned failure = 0; failure < 5; ++failure) {
        fixture f;
        auto i = f.instruction(0x70);
        auto io = f.io();
        auto b = f.binding();
        f.cs = failure == 0 ? 3 : 0;
        f.scalar_ok = failure != 1;
        if (failure == 2)
            b.tick_legacy = true;
        f.vector = failure == 3 ? 0x80000000 : 0;
        f.good = failure != 4;
        assert(!vm_pio_route(&i, &io, &b));
        assert(f.deliveries == unsigned(failure == 4));
    }
    {
        fixture f;
        auto i = f.instruction(0x20);
        auto io = f.io();
        auto b = f.binding();
        b.legacy_pic = false;
        assert(!vm_pio_route(&i, &io, &b) && !f.deliveries);
    }
    {
        fixture f;
        vm_device_state dev{};
        struct syle_uart_io uart{.ctx = &f, .fetch = nullptr, .rd = nullptr, .write = nullptr, .output = nullptr};
        syle_uefi_pio native{};
        native.devices = &dev;
        native.uart = &uart;
        auto i = f.instruction(0x3f8);
        auto io = f.io();
        auto b = f.binding();
        b.native = &native;
        assert(!vm_pio_route(&i, &io, &b) && f.deliveries == 1 && f.delivered == VM_PIO_PCI_PM);
    }
    {
        fixture f;
        static vm_device_state dev{};
        firmware_vcpu_execution bsp{};
        syle_uefi_pio native{};
        native.devices = &dev;
        native.bsp = &bsp;
        tick_dev = &dev;
        tick_clock = &bsp.firmware_apic;
        auto io = f.io();
        auto b = f.binding();
        b.native = &native;
        b.tick_legacy = true;
        b.irq_line = irq;
        auto i = f.instruction(0x3f8);
        i.qualification |= 16;
        assert(!vm_pio_route(&i, &io, &b) && ticks == 1 && !f.scalars && !f.deliveries);
        i = f.instruction(0x80);
        f.scalar_ok = false;
        assert(!vm_pio_route(&i, &io, &b) && ticks == 1 && !f.deliveries);
        f.scalar_ok = true;
        assert(!vm_pio_route(&i, &io, &b) && ticks == 2 && !f.deliveries);
    }
    puts("PIO router: device precedence, configurable PCI mapping, admission and device failures PASS");
}
