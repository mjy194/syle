#ifndef SYLE_BOOT_UEFI_MACHINE_HPP
#define SYLE_BOOT_UEFI_MACHINE_HPP

#include <cstdint>

#include "../hv/hv.hpp"
#include "../support/atomic_tx_guard.hpp"
#include "../vm/devices/platform_chipset.hpp"
#include "../vm/exit_dispatch.hpp"
#include "../vm/vcpu/irq_router.hpp"

namespace syle::boot {

    enum class machine_phase : uint8_t {
        idle = 0,
        configured,
        running,
        quiesced,
        powered_off,
        reset_requested,
        faulted
    };

    struct uefi_machine_ops {
            void *ctx{};
            bool (*run_round)(void *ctx, slice_outcome &out) noexcept {};
            bool (*quiesce_all)(void *ctx) noexcept {};
            bool (*flush_storage)(void *ctx) noexcept {};
            bool (*release_all)(void *ctx) noexcept {};
    };

    /* Top-level freestanding C++20 UEFI machine lifecycle & execution-round coordinator. */
    class uefi_machine final {
        public:
            uefi_machine() noexcept = default;
            uefi_machine(const uefi_machine &) = delete;
            uefi_machine &operator=(const uefi_machine &) = delete;
            uefi_machine(uefi_machine &&) = delete;
            uefi_machine &operator=(uefi_machine &&) = delete;

            [[nodiscard]] bool configure(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                         const uefi_machine_ops &ops) noexcept;
            [[nodiscard]] bool start() noexcept;
            [[nodiscard]] slice_outcome step_round(uint32_t owner_cpu) noexcept;
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool shutdown() noexcept;
            [[nodiscard]] bool reap() noexcept;

            [[nodiscard]] machine_phase phase() const noexcept { return _phase; }
            [[nodiscard]] hv &hypervisor() noexcept { return _hv; }
            [[nodiscard]] exit_dispatcher &dispatcher() noexcept { return _dispatcher; }
            [[nodiscard]] vm_devices::platform_chipset &chipset() noexcept { return _chipset; }
            [[nodiscard]] irq_router &bsp_irq() noexcept { return _bsp_irq; }

        private:
            hv _hv{};
            exit_dispatcher _dispatcher{};
            vm_devices::platform_chipset _chipset{};
            irq_router _bsp_irq{};
            uefi_machine_ops _ops{};
            detail::atomic_tx_state _tx{};
            machine_phase _phase{machine_phase::idle};
            bool _reset_latched{};
            bool _poweroff_latched{};
    };

}  // namespace syle::boot
#endif /* SYLE_BOOT_UEFI_MACHINE_HPP */
