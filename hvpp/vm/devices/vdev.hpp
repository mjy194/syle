#ifndef SYLE_VM_DEVICES_VDEV_HPP
#define SYLE_VM_DEVICES_VDEV_HPP

#include "../../support/atomic_tx_guard.hpp"
#include "hpet.h"
#include "pio_adapters.h"
#include "pio_retire.hpp"
#include "state.h"

namespace syle {
    class bus;
    class vclock;
    namespace vm_detail {
        struct bus_binding;
    }
}  // namespace syle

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
            lp80_state *post{};
            fcr_state *rtc{};
            fcr_access_guard *rtc_guard{};
            fwc_state *fwcfg{};
            ps2_controller_state *ps2{};
            fpp_state *pci{};
            fcon_state *console{};
            routed_ioapic_state *ioapic{};
            vrt *disk_readonly{};
            vrwt *disk_writable{};
            firmware_block_access *disk_access{};
            firmware_block_work *block_work{};

            struct extended_ops {
                    bool (*handle_post)(lp80_state *, const pio_exit &, uint64_t &rax, void *rip_ctx,
                                        bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*handle_rtc)(fcr_state *, fcr_access_guard *, const pio_exit &, uint64_t &rax,
                                       uint64_t guest_rflags, void *rip_ctx,
                                       bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*handle_fwcfg)(fwc_state *, const pio_scalar_decoded &, uint64_t &rax, uint64_t rip,
                                         unsigned len, void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*handle_ps2)(ps2_controller_state *, const pio_exit &, uint64_t &rax, uint64_t vm_now_ticks,
                                       void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*poll_ps2)(ps2_controller_state *, uint64_t vm_now_ticks, const irq_sink &) noexcept {};
                    bool (*handle_pci)(fpp_state *, const pio_scalar_decoded &, uint64_t &rax, uint64_t rip,
                                       unsigned len, uint64_t vm_now_ticks, void *rip_ctx,
                                       bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*poll_pci)(fpp_state *, const irq_sink &) noexcept {};
                    bool (*claims_console_pio)(const fcon_state *, uint16_t port) noexcept {};
                    bool (*handle_console)(fcon_state *, const pio_scalar_decoded &, uint64_t &rax, uint64_t rip,
                                           unsigned len, void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*poll_console)(fcon_state *) noexcept {};
                    bool (*handle_ioapic)(routed_ioapic_state *, uint64_t offset, unsigned width, bool write,
                                          uint64_t &value, void *commit_ctx,
                                          bool (*commit_insn)(void *, uint64_t)) noexcept {};
                    bool (*claims_disk_pio)(uint16_t port) noexcept {};
                    bool (*handle_disk_pio)(vrt *, vrwt *, firmware_block_access *, firmware_block_work *,
                                            const pio_scalar_decoded &, uint64_t &rax, uint64_t rip, unsigned len,
                                            void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) noexcept {};
                    bool (*poll_disk)(firmware_block_work *) noexcept {};
            };
            extended_ops ext{};
    };

    /* VM-shared device multiplexer with atomic SMP serialization & same-CPU reentry protection. */
    class vdev final {
        public:
            static constexpr uint64_t ioapic_mmio_base = 0xfec00000ULL;
            static constexpr uint64_t ioapic_mmio_size = 0x1000ULL;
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

            /* Bind a synchronous syle::bus view directly to this vdev.
             * When clock is provided and started, live monotonic nanoseconds are sampled
             * (ticks = ns, 100ns = ns / 100); otherwise initial_ns advances with bus::tick(now_ns). */
            void attach_bus(syle::bus &b, syle::vm_detail::bus_binding &storage,
                            const syle::vclock *clock = nullptr, uint64_t initial_ns = 0) noexcept;
            void set_bus_time(uint64_t now_ns) noexcept {
                _now_ns = now_ns;
                _has_now_ns = true;
            }

            /* Route a CPL0 PIO exit to the matching device and retire RIP. */
            [[nodiscard]] io_tx_status handle_pio(const pio_exit &ex, uint64_t &rax, uint64_t rdx,
                                                  uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                                  bool (*commit_rip)(void *, uint64_t), uint32_t cpu_id = 0) noexcept;

            /* Route a guest MMIO exit (IOAPIC 0xFEC00000..+0x1000, HPET 0xFED00000..+0x400) via two-phase commit.
             * commit_insn commits guest RIP/RF/blocking; failure latches sticky failed state. */
            [[nodiscard]] io_tx_status handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t &value,
                                                   uint64_t vm_now_100ns, void *commit_ctx,
                                                   bool (*commit_insn)(void *, uint64_t), uint32_t cpu_id = 0) noexcept;

            /* Advance time-driven pure devices and pulse due IRQs via sink. */
            [[nodiscard]] bool poll(uint64_t vm_now_ticks, uint64_t vm_now_100ns = 0, uint32_t cpu_id = 0) noexcept;

            /* Quiesce device processing; sticky failed state cannot be cleared by quiesce. */
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool failed() const noexcept;

        private:
            vm_device_state _state{};
            device_bindings _devs{};
            irq_sink _sink{};
            uint64_t pm_ticks_from(uint64_t vm_now_ticks) const noexcept;

            detail::atomic_tx_state _tx{};
            const syle::vclock *_clock{};
            uint64_t _now_ns{};
            bool _has_now_ns{};
            bool _quiesced{};
    };

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_VDEV_HPP */
