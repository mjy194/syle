#include "fw_devs.hpp"

#include "../bus.hpp"

namespace syle::vm_devices {

    namespace {

        constexpr plat_conf kDefaultPlat{};

        const plat_conf &plat_from_ctx(void *ctx) noexcept {
            return ctx ? *static_cast<const plat_conf *>(ctx) : kDefaultPlat;
        }

        io_status port92_bus_pio_tx(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_port92_io(port, width, !write, val, plat_from_ctx(ctx)) ? io_status::ok : io_status::rejected;
        }

        io_status cpuhp_bus_pio_tx(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_cpuhp_absent_io(port, width, !write, val, plat_from_ctx(ctx)) ? io_status::ok
                                                                                    : io_status::rejected;
        }

        io_status tpm_bus_mmio_tx(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            return fw_tpm_absent_mmio(gpa, width, write, val, plat_from_ctx(ctx)) ? io_status::ok : io_status::rejected;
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
        const auto &cfg = b.platform_config();
        return b.register_pio(cfg.port92_port, 1u, const_cast<plat_conf *>(&cfg), &kPort92Ops);
    }

    bool unregister_port92(bus &b) noexcept {
        const auto &cfg = b.platform_config();
        return b.unregister_pio(cfg.port92_port, 1u, &cfg);
    }

    bool register_cpuhp_absent(bus &b) noexcept {
        const auto &cfg = b.platform_config();
        auto *ctx = const_cast<plat_conf *>(&cfg);
        if (!b.register_pio(cfg.cpuhp_base_port, 4u, ctx, &kCpuhpAbsentOps))
            return false;
        if (!b.register_pio(cfg.cpuhp_cmd_port, 1u, ctx, &kCpuhpAbsentOps)) {
            (void)b.unregister_pio(cfg.cpuhp_base_port, 4u, ctx);
            return false;
        }
        return true;
    }

    bool unregister_cpuhp_absent(bus &b) noexcept {
        const auto &cfg = b.platform_config();
        const bool a = b.unregister_pio(cfg.cpuhp_base_port, 4u, &cfg);
        const bool c = b.unregister_pio(cfg.cpuhp_cmd_port, 1u, &cfg);
        return a && c;
    }

    bool register_tpm_absent(bus &b) noexcept {
        const auto &cfg = b.platform_config();
        return b.register_mmio(cfg.tpm_mmio_base, 1u, const_cast<plat_conf *>(&cfg), &kTpmAbsentOps);
    }

    bool unregister_tpm_absent(bus &b) noexcept {
        const auto &cfg = b.platform_config();
        return b.unregister_mmio(cfg.tpm_mmio_base, 1u, &cfg);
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
