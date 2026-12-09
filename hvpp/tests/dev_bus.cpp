#include <cassert>
#include <cstdio>
#include <cstdint>

#include "../vm/bus.hpp"
#include "../vm/bus_binding.hpp"
#include "../vm/devices/fw_devs.hpp"

constinit syle::bus g_constinit_bus;

namespace {

    struct mock_dev {
            uint64_t pio_val{0x12345678u};
            uint64_t mmio_val{0xdeadbeefcafebabeULL};
            uint32_t pci_val{0x80861237u};
            unsigned pio_calls{};
            unsigned mmio_calls{};
            unsigned pci_calls{};
            unsigned tick_calls{};
            unsigned close_calls{};
            bool fail_tick{};
            bool fail_close{};
            bool irq_pending{};
            uint8_t irq_vec{0x41u};
            uint8_t irq_dest{2u};
    };

    bool mock_pio(void *raw, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.pio_calls;
        if (port == 0x501u && width == 1u)
            return false;
        if (write) {
            d.pio_val = val;
        } else {
            val = d.pio_val;
        }
        return true;
    }

    bool mock_mmio(void *raw, uint64_t, uint8_t, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.mmio_calls;
        if (write) {
            d.mmio_val = val;
        } else {
            val = d.mmio_val;
        }
        return true;
    }

    bool mock_pci(void *raw, uint8_t, uint16_t, uint8_t, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.pci_calls;
        if (write) {
            d.pci_val = static_cast<uint32_t>(val);
        } else {
            val = d.pci_val;
        }
        return true;
    }

    bool mock_tick(void *raw, uint64_t) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.tick_calls;
        return !d.fail_tick;
    }

    bool mock_poll_irq(void *raw, uint8_t &vec, uint8_t &dest) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        if (!d.irq_pending)
            return false;
        vec = d.irq_vec;
        dest = d.irq_dest;
        d.irq_pending = false;
        return true;
    }

    bool mock_try_close(void *raw) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.close_calls;
        return !d.fail_close;
    }

    constexpr syle::dev_ops kMockOps{mock_pio, mock_mmio, mock_pci, mock_tick, mock_poll_irq, mock_try_close};

}  // namespace

int main() {
    // 1. Constinit bus starts empty.
    assert(g_constinit_bus.pio_count() == 0);
    assert(g_constinit_bus.mmio_count() == 0);
    assert(g_constinit_bus.pci_count() == 0);
    assert(g_constinit_bus.device_count() == 0);
    assert(!g_constinit_bus.tick_failed());

    // 2. PIO / MMIO / PCI registration, overlap rejection, boundary checks, and unregistration.
    syle::bus b;
    mock_dev dev{};
    assert(!b.register_pio(0x500u, 0u, &dev, &kMockOps));
    assert(!b.register_pio(0xffffu, 2u, &dev, &kMockOps));
    assert(!b.register_pio(0x500u, 4u, &dev, nullptr));
    assert(b.register_pio(0x500u, 4u, &dev, &kMockOps));
    assert(b.pio_count() == 1);
    assert(!b.register_pio(0x502u, 4u, &dev, &kMockOps));  // overlap rejected
    assert(!b.register_pio(0x4ffu, 2u, &dev, &kMockOps));  // overlap rejected

    uint64_t val = 0xaa55u;
    assert(b.pio(0x500u, 2u, true, val));
    assert(dev.pio_val == 0xaa55u && dev.pio_calls == 1);
    val = 0;
    assert(b.pio(0x500u, 2u, false, val) && val == 0xaa55u);
    // Straddling access past end of registered range must fail without mutating val.
    val = 0x77u;
    assert(!b.pio(0x503u, 2u, false, val) && val == 0x77u);
    // Device-rejected access preserves caller value.
    val = 0x99u;
    assert(!b.pio(0x501u, 1u, false, val) && val == 0x99u);
    assert(b.unregister_pio(0x500u, 4u, &dev) && b.pio_count() == 0);

    // MMIO including top-of-address-space overflow guard.
    assert(!b.register_mmio(UINT64_MAX - 2u, 4u, &dev, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &dev, &kMockOps));
    assert(!b.register_mmio(UINT64_C(0xfee00fff), 0x10u, &dev, &kMockOps));  // overlap
    val = 0;
    assert(b.mmio(UINT64_C(0xfee00010), 8u, false, val) && val == 0xdeadbeefcafebabeULL);
    val = 0x1122334455667788ULL;
    assert(b.mmio(UINT64_C(0xfee00010), 8u, true, val) && dev.mmio_val == 0x1122334455667788ULL);
    assert(!b.mmio(UINT64_C(0xfee00ffc), 8u, false, val));  // straddles end
    assert(b.unregister_mmio(UINT64_C(0xfee00000), 0x1000u, &dev) && b.mmio_count() == 0);

    // PCI config slot registration & access.
    assert(!b.register_pci(32u, &dev, &kMockOps));
    assert(b.register_pci(3u, &dev, &kMockOps) && b.pci_count() == 1);
    assert(!b.register_pci(3u, &dev, &kMockOps));  // duplicate
    val = 0;
    assert(b.pci_cfg(3u, 0u, 4u, false, val) && val == 0x80861237u);
    val = 0x12345678u;
    assert(b.pci_cfg(3u, 4u, 4u, true, val) && dev.pci_val == 0x12345678u);
    assert(b.unregister_pci(3u, &dev) && b.pci_count() == 0);

    // 3. Firmware stubs pack: Port 92, CPUHP absent, TPM absent + atomic rollback on conflict.
    assert(syle::vm_devices::register_firmware_stubs(b));
    assert(b.pio_count() == 3 && b.mmio_count() == 1);

    // Port 92: read yields 0x02 in low byte preserving high bytes; write accepts only 0x02.
    val = UINT64_C(0x12345600);
    assert(b.pio(0x92u, 1u, false, val) && val == UINT64_C(0x12345602));
    val = 2u;
    assert(b.pio(0x92u, 1u, true, val));
    val = 3u;
    assert(!b.pio(0x92u, 1u, true, val));

    // CPUHP absent: 0xaf00 read=0xffffffff, write=0; 0xaf05 write=0.
    val = 0;
    assert(b.pio(0xaf00u, 4u, false, val) && val == UINT64_C(0xffffffff));
    val = 0;
    assert(b.pio(0xaf00u, 4u, true, val));
    val = 1;
    assert(!b.pio(0xaf00u, 4u, true, val));
    val = 0;
    assert(b.pio(0xaf05u, 1u, true, val));
    assert(!b.pio(0xaf05u, 1u, false, val));

    // TPM absent: 0xfed40000 1-byte read returns 0xff; write rejected.
    val = 0;
    assert(b.mmio(UINT64_C(0xfed40000), 1u, false, val) && val == UINT64_C(0xff));
    assert(!b.mmio(UINT64_C(0xfed40000), 1u, true, val));

    // Atomic rollback: pre-occupy TPM MMIO and verify register_firmware_stubs leaves PIO clean.
    syle::vm_devices::unregister_firmware_stubs(b);
    assert(b.pio_count() == 0 && b.mmio_count() == 0);
    assert(b.register_mmio(UINT64_C(0xfed40000), 1u, &dev, &kMockOps));
    assert(!syle::vm_devices::register_firmware_stubs(b));
    assert(b.pio_count() == 0 && b.mmio_count() == 1);
    assert(b.unregister_mmio(UINT64_C(0xfed40000), 1u, &dev));

    // 4. Device lifecycle: poll_irq, tick fail-closed latching, and fail-closed try_close_all retention/retry.
    assert(b.register_device(&dev, &kMockOps) && b.device_count() == 1);
    assert(!b.register_device(&dev, &kMockOps));  // duplicate
    dev.irq_pending = true;
    uint8_t vec = 0, dest = 0;
    assert(b.poll_irq(vec, dest) && vec == 0x41u && dest == 2u);
    assert(!b.poll_irq(vec, dest));

    b.tick(1000u);
    assert(dev.tick_calls == 1 && !b.tick_failed());
    dev.fail_tick = true;
    b.tick(2000u);
    assert(dev.tick_calls == 2 && b.tick_failed());
    // Sticky tick fault suppresses further ticks and IRQ polls.
    dev.fail_tick = false;
    dev.irq_pending = true;
    b.tick(3000u);
    assert(dev.tick_calls == 2 && !b.poll_irq(vec, dest));

    // Fail-closed try_close_all retains failing device + its routes until retry,
    // immediately removes routes of closed devices, and clears route-only entries once all close.
    mock_dev peer{};
    assert(b.register_device(&peer, &kMockOps) && b.device_count() == 2);
    assert(b.register_pio(0x500u, 4u, &dev, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &dev, &kMockOps));
    assert(b.register_pci(3u, &dev, &kMockOps));
    assert(b.register_pio(0x510u, 4u, &peer, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee10000), 0x1000u, &peer, &kMockOps));
    assert(b.register_pci(4u, &peer, &kMockOps));
    assert(syle::vm_devices::register_firmware_stubs(b));

    dev.fail_close = true;
    assert(!b.try_close_all() && b.device_count() == 1 && dev.close_calls == 1 && peer.close_calls == 1);
    // Peer closed: its routes are gone; dev failed close: its routes remain for retry.
    const unsigned pio_before = dev.pio_calls;
    const unsigned mmio_before = dev.mmio_calls;
    const unsigned pci_before = dev.pci_calls;
    val = 0;
    assert(b.pio(0x500u, 4u, false, val) && dev.pio_calls == pio_before + 1);
    assert(b.mmio(UINT64_C(0xfee00000), 4u, false, val) && dev.mmio_calls == mmio_before + 1);
    assert(b.pci_cfg(3u, 0u, 4u, false, val) && dev.pci_calls == pci_before + 1);
    assert(!b.pio(0x510u, 4u, false, val) && peer.pio_calls == 0);
    assert(!b.mmio(UINT64_C(0xfee10000), 4u, false, val) && peer.mmio_calls == 0);
    assert(!b.pci_cfg(4u, 0u, 4u, false, val) && peer.pci_calls == 0);

    // Retry succeeds: dev and all remaining routes (including firmware stubs) are cleared.
    dev.fail_close = false;
    assert(b.try_close_all() && b.device_count() == 0 && dev.close_calls == 2);
    assert(b.pio_count() == 0 && b.mmio_count() == 0 && b.pci_count() == 0);
    assert(!b.pio(0x500u, 4u, false, val) && dev.pio_calls == pio_before + 1);
    assert(!b.mmio(UINT64_C(0xfee00000), 4u, false, val) && dev.mmio_calls == mmio_before + 1);
    assert(!b.pci_cfg(3u, 0u, 4u, false, val) && dev.pci_calls == pci_before + 1);

    std::puts("dev_bus: table-driven PIO/MMIO/PCI, firmware stubs rollback, tick fault latch and fail-closed close PASS");
    return 0;
}
