#ifndef SYLE_VM_DEVICES_PC_FIRMWARE_HPP
#define SYLE_VM_DEVICES_PC_FIRMWARE_HPP

#include <stddef.h>
#include <stdint.h>

#include "../plat_conf.h"
#include "dev_ops.hpp"

namespace syle {
    class bus;
    class vlapic;
}

namespace syle::vm_devices {

    /* Pure guest-visible PC/ISA firmware device pack required by OVMF and Linux/Windows boot:
     *   - Cascaded 8259 PIC (0x20..0x21, 0xa0..0xa1) and ELCR (0x4d0..0x4d1)
     *   - PIT 8254 (0x40..0x43) + Speaker/Gate port (0x61)
     *   - CMOS / RTC (0x70..0x71)
     *   - POST delay port (0x80) & QEMU/OVMF debugcon (0x402)
     *   - PCI reset control port (0xcf9; reset requests are rejected until guest reset is implemented)
     *   - PIIX4 PM I/O (0xb000..0xb00b) + i440FX/PIIX4 PCI config helpers
     *
     * All fields are zero-initialized so static instances remain in .bss. */
    class pc_firmware final {
        public:
            using now_ns_fn = uint64_t (*)(void *ctx) noexcept;
            using ioapic_deliver_fn = void (*)(void *ctx, uint32_t pin, uint32_t dest_apic, bool logical, uint8_t vec,
                                               bool level) noexcept;

            static constexpr unsigned kIoapicPins = 24u;

            struct config {
                    plat_conf platform{};
                    uint64_t low_ram_bytes{};
                    uint64_t high_ram_bytes{};
                    uint32_t vcpu_count{1u};
                    void *clock_ctx{};
                    now_ns_fn now_ns{};
                    void *irq_ctx{};
                    ioapic_deliver_fn ioapic_deliver{};
            };

            constexpr pc_firmware() noexcept = default;

            void init(const config &cfg) noexcept;
            void reset() noexcept;

            [[nodiscard]] bool register_on(bus &b) noexcept;
            void unregister_from(bus &b) noexcept;
            [[nodiscard]] io_status handle_reset_port(uint8_t width, bool write, uint64_t &val) noexcept;

            /* PCI config space helpers for bus 0 host bridge (00:00.0) and PIIX4 PM (00:01.3). */
            [[nodiscard]] io_status handle_pci_cfg(uint8_t dev_fn, unsigned reg_off, uint8_t width, bool write,
                                                   uint64_t &val) noexcept;

            [[nodiscard]] bool poweroff_requested() const noexcept {
                return _pm_poweroff;
            }

            [[nodiscard]] uint16_t pm_base() const noexcept {
                return _pm_enable ? static_cast<uint16_t>(_pmba & 0xfffeu) : 0u;
            }

            [[nodiscard]] uint64_t hpet_expirations() const noexcept {
                return _hpet_expirations;
            }

            [[nodiscard]] uint64_t hpet_status_clears() const noexcept {
                return _hpet_status_clears;
            }

            [[nodiscard]] uint64_t hpet_status_reads() const noexcept {
                return _hpet_status_reads;
            }

            [[nodiscard]] uint64_t hpet_status_writes() const noexcept {
                return _hpet_status_writes;
            }

            [[nodiscard]] uint64_t hpet_last_status_write() const noexcept {
                return _hpet_last_status_write;
            }

            [[nodiscard]] uint32_t ioapic_last_low() const noexcept {
                return _ioapic_last_low;
            }

            [[nodiscard]] uint32_t ioapic_last_high() const noexcept {
                return _ioapic_last_high;
            }

            /* Advance PIT channel 0 / HPET and update edge/level IRQ sources on 8259 PIC + IOAPIC. */
            void poll_pit0() noexcept;
            void poll_hpet() noexcept;
            void set_irq_level(uint8_t irq, bool high) noexcept;
            void ioapic_eoi(uint8_t vec) noexcept;
            [[nodiscard]] bool has_pending_irq() const noexcept;
            // With a target, acknowledge only after the LAPIC queues the IRQ.
            [[nodiscard]] bool pop_irq(uint8_t &out_vec, vlapic *target = nullptr) noexcept;

            [[nodiscard]] uint32_t take_eoi_count() noexcept {
                const uint32_t n = _pic_eoi_count;
                _pic_eoi_count = 0u;
                return n;
            }

        private:
            struct pic_chip {
                    uint8_t icw_phase{};
                    uint8_t vector_base{};
                    uint8_t cascade{};
                    uint8_t imr_inv{}; /* stored inverted so zero-init == 0xff (all masked) */
                    uint8_t edges{};
                    uint8_t isr{};
                    uint8_t asserted{};
                    uint8_t elcr{};
                    uint8_t read_sel{}; /* 0 = IRR, 1 = ISR */
                    bool aeoi{};

                    uint8_t irr() const noexcept { return edges | (asserted & elcr); }
                    unsigned select(uint8_t requests) const noexcept;
                    void acknowledge(unsigned line) noexcept;
            };

            struct pit_channel {
                    uint16_t reload{};
                    uint16_t latch{};
                    uint64_t start_ns{};
                    uint8_t mode{};
                    uint8_t access{};
                    bool latched{};
                    bool rw_hi{};
                    bool running{};
            };

            struct ioapic_pin {
                    uint32_t low{};
                    uint32_t high{};
                    bool asserted{};
                    bool remote_irr{};
            };

            uint64_t sample_ns() const noexcept;
            uint64_t pm_ticks() const noexcept;
            uint64_t hpet_ticks() const noexcept;
            uint8_t master_irr(unsigned slave_line) const noexcept;
            unsigned pending_irq() const noexcept;
            void set_ioapic_level(uint8_t irq, bool high) noexcept;
            void ioapic_try_deliver(unsigned pin) noexcept;

            io_status pio_pic(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status pio_pit(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status pio_port61(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status pio_cmos(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status pio_pm(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status pio_misc(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status mmio_ioapic(uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept;
            io_status mmio_hpet(uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept;

            static io_status cb_pic(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_pit(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_port61(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_cmos(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_pm(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_misc(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_ioapic(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept;
            static io_status cb_hpet(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept;

            uint64_t _low_ram_bytes{};
            plat_conf _platform{};
            uint64_t _high_ram_bytes{};
            uint32_t _vcpu_count{};
            void *_clock_ctx{};
            now_ns_fn _now_ns{};
            void *_irq_ctx{};
            ioapic_deliver_fn _ioapic_deliver{};
            uint64_t _origin_ns{};
            bool _platform_valid{true};
            bool _initialized{};

            pic_chip _pic[2]{};
            pit_channel _pit[3]{};
            uint64_t _pit0_periods{};
            uint32_t _pic_eoi_count{};
            uint8_t _port61{};
            uint8_t _cmos_index{};
            uint8_t _cmos_shutdown{};
            uint8_t _cmos_status_b{};
            uint32_t _pmba{};
            bool _pm_enable{};
            bool _pm_sci_en{};
            uint64_t _pm_last_ticks{};
            bool _pm_tmr_sts{};
            bool _pm_tmr_en{};
            bool _pm_poweroff{};

            uint8_t _ioapic_sel{};
            uint32_t _ioapic_id{};
            uint32_t _ioapic_last_low{};
            uint32_t _ioapic_last_high{};
            ioapic_pin _ioapic_pins[kIoapicPins]{};

            uint64_t _hpet_count{};
            uint64_t _hpet_start_ns{};
            bool _hpet_enabled{};
            uint32_t _hpet_t0_cmp{};
            uint32_t _hpet_t0_period{};
            uint64_t _hpet_t0_deadline{};
            uint64_t _hpet_status{};
            uint64_t _hpet_expirations{};
            uint64_t _hpet_status_clears{};
            uint64_t _hpet_status_reads{};
            uint64_t _hpet_status_writes{};
            uint64_t _hpet_last_status_write{};
            bool _hpet_t0_int_en{};
            bool _hpet_t0_level{};
            bool _hpet_t0_periodic{};
            bool _hpet_t0_set_val{};
            bool _hpet_t0_armed{};
            uint32_t _hpet_cmp[3]{};

            uint16_t _reg_mask{};
            uint8_t _mmio_reg_mask{};
    };

}  // namespace syle::vm_devices

#endif /* SYLE_VM_DEVICES_PC_FIRMWARE_HPP */
