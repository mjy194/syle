#include "fw_devs.hpp"

#include "../bus.hpp"

namespace syle::vm_devices {

    namespace {

        io_status port92_bus_pio_tx(void *, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_port92_io(port, width, !write, val) ? io_status::ok : io_status::rejected;
        }

        io_status cpuhp_bus_pio_tx(void *, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_cpuhp_absent_io(port, width, !write, val) ? io_status::ok : io_status::rejected;
        }

        io_status tpm_bus_mmio_tx(void *, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_tpm_absent_mmio(gpa, width, write, val) ? io_status::ok : io_status::rejected;
        }

        io_status rom_write_ignore_mmio_tx(void *, uint64_t, uint8_t width, bool write, uint64_t &) noexcept {
            if (!write || (width != 1u && width != 2u && width != 4u && width != 8u))
                return io_status::rejected;
            return io_status::ok;
        }

        constexpr dev_ops kPort92Ops{.pio_tx = port92_bus_pio_tx};
        constexpr dev_ops kCpuhpAbsentOps{.pio_tx = cpuhp_bus_pio_tx};
        constexpr dev_ops kTpmAbsentOps{.mmio_tx = tpm_bus_mmio_tx};
        constexpr dev_ops kRomWriteIgnoreOps{.mmio_tx = rom_write_ignore_mmio_tx};

    }  // namespace

    const dev_ops &fw_port92_ops() noexcept {
        return kPort92Ops;
    }

    const dev_ops &fw_cpuhp_absent_ops() noexcept {
        return kCpuhpAbsentOps;
    }

    const dev_ops &fw_tpm_absent_ops() noexcept {
        return kTpmAbsentOps;
    }

    bool register_port92(bus &b) noexcept {
        return b.register_pio(0x92u, 1u, nullptr, &kPort92Ops);
    }

    bool unregister_port92(bus &b) noexcept {
        return b.unregister_pio(0x92u, 1u, nullptr);
    }

    bool register_cpuhp_absent(bus &b) noexcept {
        if (!b.register_pio(0xaf00u, 4u, nullptr, &kCpuhpAbsentOps))
            return false;
        if (!b.register_pio(0xaf05u, 1u, nullptr, &kCpuhpAbsentOps)) {
            (void)b.unregister_pio(0xaf00u, 4u, nullptr);
            return false;
        }
        return true;
    }

    bool unregister_cpuhp_absent(bus &b) noexcept {
        const bool a = b.unregister_pio(0xaf00u, 4u, nullptr);
        const bool c = b.unregister_pio(0xaf05u, 1u, nullptr);
        return a && c;
    }

    bool register_tpm_absent(bus &b) noexcept {
        return b.register_mmio(UINT64_C(0xfed40000), 1u, nullptr, &kTpmAbsentOps);
    }

    bool unregister_tpm_absent(bus &b) noexcept {
        return b.unregister_mmio(UINT64_C(0xfed40000), 1u, nullptr);
    }

    bool register_firmware_stubs(bus &b) noexcept {
        if (!register_port92(b))
            return false;
        if (!register_cpuhp_absent(b)) {
            (void)unregister_port92(b);
            return false;
        }
        if (!register_tpm_absent(b)) {
            (void)unregister_cpuhp_absent(b);
            (void)unregister_port92(b);
            return false;
        }
        return true;
    }

    void unregister_firmware_stubs(bus &b) noexcept {
        (void)unregister_tpm_absent(b);
        (void)unregister_cpuhp_absent(b);
        (void)unregister_port92(b);
    }

    bool register_rom_write_ignore(bus &b, uint64_t base, uint64_t size) noexcept {
        return size != 0u && b.register_mmio(base, size, nullptr, &kRomWriteIgnoreOps);
    }

    bool unregister_rom_write_ignore(bus &b, uint64_t base, uint64_t size) noexcept {
        return size != 0u && b.unregister_mmio(base, size, nullptr);
    }

}  // namespace syle::vm_devices
