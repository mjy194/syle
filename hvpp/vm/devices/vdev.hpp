#ifndef SYLE_VM_DEVICES_VDEV_HPP
#define SYLE_VM_DEVICES_VDEV_HPP

#include "../../support/atomic_tx_guard.hpp"
#include "hpet.h"
#include "pio_adapters.h"
#include "pio_retire.hpp"
#include "state.h"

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
            hpet_device *hpet{};
            hpet_delivery *hpet_deliv{};
            hpet_access_guard *hpet_guard{};
    };

    /* VM-shared device multiplexer with atomic SMP serialization & same-CPU reentry protection. */
    class vdev final {
        public:
            static constexpr uint64_t hpet_mmio_base = 0xfed00000ULL;
            static constexpr uint64_t hpet_mmio_size = 0x400ULL;

            vdev() noexcept = default;

            ~vdev() noexcept {
                if (_tx.is_busy() || _state.disk_attached || _state.disk_access.busy || _state.block_work.active)
                    __builtin_trap();
            }

            // Owner has closed admission and drained all runtime borrows.
            bool retire() noexcept {
                if (_tx.is_busy() || _state.disk_attached || _state.disk_access.busy || _state.block_work.active)
                    return false;
                _quiesced = true;
                return true;
            }

            vm_device_state &state() noexcept {
                return _state;
            }

            vdev(const vdev &) = delete;
            vdev &operator=(const vdev &) = delete;
            vdev(vdev &&) = delete;
            vdev &operator=(vdev &&) = delete;

            /* Bind resident device records and sink; fails if already failed or busy. */
            [[nodiscard]] bool bind(const device_bindings &devs, const irq_sink &sink) noexcept;

            /* Route a CPL0 byte PIO exit to the matching device and retire RIP. */
            [[nodiscard]] io_tx_status handle_pio(const pio_exit &ex, uint64_t &rax, uint64_t rdx,
                                                  uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                                  bool (*commit_rip)(void *, uint64_t), uint32_t cpu_id = 0) noexcept;

            /* Route a guest MMIO exit (HPET 0xFED00000..+0x400) via two-phase commit.
             * commit_insn commits guest RIP/RF/blocking; failure latches sticky failed state. */
            [[nodiscard]] io_tx_status handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t &value,
                                                   uint64_t vm_now_100ns, void *commit_ctx,
                                                   bool (*commit_insn)(void *, uint64_t), uint32_t cpu_id = 0) noexcept;

            /* Advance time-driven pure devices (PIT2, HPET) and pulse due IRQs via sink. */
            [[nodiscard]] bool poll(uint64_t vm_now_ticks, uint64_t vm_now_100ns = 0, uint32_t cpu_id = 0) noexcept;

            /* Quiesce device processing; sticky failed state cannot be cleared by quiesce. */
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool failed() const noexcept;

        private:
            vm_device_state _state{};
            device_bindings _devs{};
            irq_sink _sink{};
            detail::atomic_tx_state _tx{};
            bool _quiesced{};
    };

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_VDEV_HPP */
