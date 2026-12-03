#ifndef SYLE_VM_DEVICES_VDEV_HPP
#define SYLE_VM_DEVICES_VDEV_HPP

#include "pio_adapters.h"
#include "pio_retire.hpp"

namespace syle::vm_devices {

    /* Narrow device-to-VM notification callbacks; devices never access vcpu directly. */
    struct irq_sink {
            void *ctx{};
            void (*raise_irq)(void *ctx, uint32_t gsi, bool level) noexcept {};
            void (*request_reset)(void *ctx) noexcept {};
            void (*request_poweroff)(void *ctx) noexcept {};
    };

    /* Borrowed pure device states owned by the VM. Null pointers omit that device. */
    struct device_bindings {
            lpit2 *pit2{};
            linux_uart *uart{};
            lpic_state *pic{};
            lpd_domain *legacy{};
    };

    /* Stage-1 VM device multiplexer over PIO retirement transactions. */
    class vdev final {
        public:
            vdev() noexcept = default;
            vdev(const vdev &) = delete;
            vdev &operator=(const vdev &) = delete;
            vdev(vdev &&) = delete;
            vdev &operator=(vdev &&) = delete;

            /* Bind resident device records and sink; fails if already failed or busy. */
            [[nodiscard]] bool bind(const device_bindings &devs, const irq_sink &sink) noexcept;

            /* Route a CPL0 byte PIO exit to the matching device and retire RIP.
             * Returns rejected for unmapped ports without mutating state or VMCS. */
            [[nodiscard]] io_tx_status handle_pio(const pio_exit &ex, uint64_t &rax, uint64_t rdx,
                                                  uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                                  bool (*commit_rip)(void *, uint64_t)) noexcept;

            /* Advance time-driven pure devices (e.g. PIT2) to vm_now_ticks. */
            [[nodiscard]] bool poll(uint64_t vm_now_ticks) noexcept;

            /* Quiesce device processing; sticky failed state cannot be cleared by quiesce. */
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool failed() const noexcept;

        private:
            device_bindings _devs{};
            irq_sink _sink{};
            bool _busy{};
            bool _failed{};
            bool _quiesced{};
    };

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_VDEV_HPP */
