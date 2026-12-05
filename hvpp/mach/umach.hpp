#pragma once

#include <cstdint>
#include <type_traits>

#include "umach.h"

#include "../hv/hv.hpp"
#include "../support/atomic_tx_guard.hpp"
#include "../vm/devices/platform_chipset.hpp"
#include "../vm/exit_dispatch.hpp"
#include "../vm/vcpu/irq_router.hpp"

namespace syle::mach {

    using umach_conf = syle_uefi_machine_config;

    [[nodiscard]] bool install();

    struct umach_ops {
            void *ctx{};
            bool (*quiesce_all)(void *ctx) noexcept {};
            bool (*flush_storage)(void *ctx) noexcept {};
            bool (*release_all)(void *ctx) noexcept {};
    };

    /* UEFI platform assembly and resource teardown. VMM owns power and execution admission. */
    class umach final {
        public:
            umach() noexcept = default;
            umach(const umach &) = delete;
            umach &operator=(const umach &) = delete;
            umach(umach &&) = delete;
            umach &operator=(umach &&) = delete;

            [[nodiscard]] bool conf(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                         const umach_ops &ops) noexcept;
            static constexpr uint32_t max_vcpus = 128u;

            [[nodiscard]] static constexpr bool valid_storage_backend(syle_storage_backend backend) noexcept {
                return backend == SYLE_STORAGE_LEGACY_VIRTIO || backend == SYLE_STORAGE_PASSTHROUGH_NVME;
            }

            [[nodiscard]] static constexpr bool valid_config(const syle_uefi_machine_config &cfg) noexcept {
                if (!cfg.vcpu_count || cfg.vcpu_count > max_vcpus)
                    return false;
                using profile_value = std::underlying_type_t<syle_acpi_profile>;
                profile_value profile{};
                if (std::is_constant_evaluated()) {
                    profile = static_cast<profile_value>(cfg.profile.acpi_profile);
                } else {
                    // Validate the C input before loading it as a C++ enum.
                    __builtin_memcpy(&profile, &cfg.profile.acpi_profile, sizeof profile);
                }
                return (profile == SYLE_ACPI_PROFILE_MINIMAL || profile == SYLE_ACPI_PROFILE_FULL_PC) &&
                       valid_storage_backend(cfg.storage_backend);
            }

            [[nodiscard]] bool conf(const umach_conf &cfg, const hv_backend_ops &backend,
                                         const vm_exit_handlers &handlers, const umach_ops &ops) noexcept;
            [[nodiscard]] bool conf(const umach_conf &cfg, void *ctx,
                                    bool (*quiesce)(void *) noexcept,
                                    bool (*flush)(void *) noexcept,
                                    bool (*release)(void *) noexcept) noexcept;
            [[nodiscard]] bool setup(ffc_state *fwcfg, uint64_t ram_size,
                                                 bool (*init_profile)(ffc_state *, uint64_t, unsigned,
                                                                      syle_acpi_profile)) noexcept;
            [[nodiscard]] bool select_storage(syle_storage_backend backend) noexcept;
            [[nodiscard]] syle_storage_backend storage() const noexcept { return _config.storage_backend; }
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool flush() noexcept;
            [[nodiscard]] bool reap() noexcept;

            [[nodiscard]] bool configured() const noexcept { return _configured; }
            [[nodiscard]] bool faulted() const noexcept { return _faulted || _tx.is_failed(); }
            [[nodiscard]] bool assembled() const noexcept { return _platform_assembled; }
            [[nodiscard]] const syle_uefi_machine_config &config() const noexcept { return _config; }
            // Platform request latches are receipts, not management phase transitions.
            [[nodiscard]] bool reset_latched() const noexcept { return _reset_latched; }
            [[nodiscard]] bool poweroff_latched() const noexcept { return _poweroff_latched; }
            // The assembly owner may pass this borrowed sink to platform devices.
            [[nodiscard]] vm_devices::irq_sink platform_signals() noexcept;
            [[nodiscard]] hv &hypervisor() noexcept { return _hv; }
            [[nodiscard]] exit_dispatcher &dispatcher() noexcept { return _dispatcher; }
            [[nodiscard]] vm_devices::platform_chipset &chipset() noexcept { return _chipset; }
            [[nodiscard]] irq_router &bsp_irq() noexcept { return _bsp_irq; }

        private:
            [[nodiscard]] bool perform(bool (*action)(void *) noexcept) noexcept;
            bool fault() noexcept;

            hv _hv{};
            exit_dispatcher _dispatcher{};
            vm_devices::platform_chipset _chipset{};
            irq_router _bsp_irq{};
            umach_ops _ops{};
            syle_uefi_machine_config _config{};
            syle::detail::atomic_tx_state _tx{};
            bool _configured{};
            bool _faulted{};
            bool _reset_latched{};
            bool _poweroff_latched{};
            bool _platform_assembled{};
    };

}  // namespace syle::mach
