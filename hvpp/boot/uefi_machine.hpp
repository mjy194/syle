#ifndef SYLE_BOOT_UEFI_MACHINE_HPP
#define SYLE_BOOT_UEFI_MACHINE_HPP

#include <cstdint>
#include <type_traits>

#include "uefi_machine.h"

#include "../hv/hv.hpp"
#include "../support/atomic_tx_guard.hpp"
#include "../vm/devices/platform_chipset.hpp"
#include "../vm/exit_dispatch.hpp"
#include "../vm/vcpu/irq_router.hpp"

namespace syle::boot {

    struct uefi_machine_ops {
            void *ctx{};
            bool (*quiesce_all)(void *ctx) noexcept {};
            bool (*flush_storage)(void *ctx) noexcept {};
            bool (*release_all)(void *ctx) noexcept {};
    };

    /* UEFI platform assembly and resource teardown. VMM owns power and execution admission. */
    class uefi_machine final {
        public:
            uefi_machine() noexcept = default;
            uefi_machine(const uefi_machine &) = delete;
            uefi_machine &operator=(const uefi_machine &) = delete;
            uefi_machine(uefi_machine &&) = delete;
            uefi_machine &operator=(uefi_machine &&) = delete;

            [[nodiscard]] bool configure(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                         const uefi_machine_ops &ops) noexcept;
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

            [[nodiscard]] bool configure(const syle_uefi_machine_config &cfg, const hv_backend_ops &backend,
                                         const vm_exit_handlers &handlers, const uefi_machine_ops &ops) noexcept;
            [[nodiscard]] bool assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                                 bool (*init_profile)(ffc_state *, uint64_t, unsigned,
                                                                      syle_acpi_profile)) noexcept;
            [[nodiscard]] bool select_storage(syle_storage_backend backend) noexcept;
            [[nodiscard]] syle_storage_backend storage_backend() const noexcept { return _config.storage_backend; }
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool flush_storage() noexcept;
            [[nodiscard]] bool reap() noexcept;

            [[nodiscard]] bool is_configured() const noexcept { return _configured; }
            [[nodiscard]] bool is_faulted() const noexcept { return _faulted || _tx.is_failed(); }
            [[nodiscard]] bool is_platform_assembled() const noexcept { return _platform_assembled; }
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
            uefi_machine_ops _ops{};
            syle_uefi_machine_config _config{};
            detail::atomic_tx_state _tx{};
            bool _configured{};
            bool _faulted{};
            bool _reset_latched{};
            bool _poweroff_latched{};
            bool _platform_assembled{};
    };

}  // namespace syle::boot
#endif /* SYLE_BOOT_UEFI_MACHINE_HPP */
