#include "pc_firmware.hpp"

#include "../bus.hpp"

namespace syle::vm_devices {

    namespace {
        constexpr uint64_t kPitHz = UINT64_C(1193182);
        constexpr uint64_t kPmTimerHz = UINT64_C(3579545);
        constexpr uint64_t kNsPerSec = UINT64_C(1000000000);

        constexpr uint8_t to_bcd(unsigned v) noexcept {
            return static_cast<uint8_t>(((v / 10u) << 4) | (v % 10u));
        }

        uint64_t ns_to_ticks(uint64_t ns, uint64_t hz) noexcept {
            const uint64_t sec = ns / kNsPerSec;
            const uint64_t rem = ns % kNsPerSec;
            return sec * hz + (rem * hz) / kNsPerSec;
        }
    }  // namespace

    void pc_firmware::init(const config &cfg) noexcept {
        *this = pc_firmware{};
        _low_ram_bytes = cfg.low_ram_bytes;
        _high_ram_bytes = cfg.high_ram_bytes;
        _vcpu_count = cfg.vcpu_count ? cfg.vcpu_count : 1u;
        _clock_ctx = cfg.clock_ctx;
        _now_ns = cfg.now_ns;
        _irq_ctx = cfg.irq_ctx;
        _ioapic_deliver = cfg.ioapic_deliver;
        _origin_ns = sample_ns();
        _cmos_status_b = 0x02u; /* 24-hour mode */
        _pmba = 0x1u;           /* I/O space indicator bit */
        _pm_sci_en = true;      /* FADT SMI_CMD=0: hardware starts in ACPI mode */
        for (unsigned i = 0u; i < kIoapicPins; ++i)
            _ioapic_pins[i].low = UINT32_C(0x10000); /* masked */
    }

    void pc_firmware::reset() noexcept {
        *this = pc_firmware{};
    }

    uint64_t pc_firmware::sample_ns() const noexcept {
        return _now_ns ? _now_ns(_clock_ctx) : 0u;
    }

    uint64_t pc_firmware::pm_ticks() const noexcept {
        const uint64_t now = sample_ns();
        const uint64_t elapsed = (now >= _origin_ns) ? (now - _origin_ns) : 0u;
        return ns_to_ticks(elapsed, kPmTimerHz);
    }

    uint64_t pc_firmware::hpet_ticks() const noexcept {
        uint64_t count = _hpet_count;
        if (_hpet_enabled) {
            const uint64_t now = sample_ns();
            const uint64_t elapsed = (now >= _hpet_start_ns) ? (now - _hpet_start_ns) : 0u;
            count += elapsed / 100u; /* 10 MHz = 100 ns per tick */
        }
        return count;
    }

    void pc_firmware::ioapic_try_deliver(unsigned pin) noexcept {
        if (pin >= kIoapicPins || !_ioapic_deliver)
            return;
        auto &p = _ioapic_pins[pin];
        if ((p.low & UINT32_C(0x10000)) != 0u)
            return;
        const uint8_t vec = static_cast<uint8_t>(p.low & 0xffu);
        if (vec < 32u)
            return;
        const bool level = (p.low & UINT32_C(0x8000)) != 0u;
        if (level && (!p.asserted || p.remote_irr))
            return;
        const bool logical = (p.low & UINT32_C(0x800)) != 0u;
        const uint32_t raw_dest = (p.high >> 24) & 0xffu;
        const uint32_t dest = logical ? raw_dest : ((raw_dest < _vcpu_count) ? raw_dest : 0u);
        if (level)
            p.remote_irr = true;
        _ioapic_last_low = p.low;
        _ioapic_last_high = p.high;
        _ioapic_deliver(_irq_ctx, pin, dest, logical, vec, level);
    }

    io_status pc_firmware::handle_reset_port(uint8_t width, bool write, uint64_t &val) noexcept {
        return pio_misc(0xcf9u, width, write, val);
    }

    io_status pc_firmware::pio_pic(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (width != 1u)
            return io_status::rejected;
        const unsigned idx = (port >= 0xa0u) ? 1u : 0u;
        auto &chip = _pic[idx];
        const bool is_data = (port & 1u) != 0u;
        if (!write) {
            if (is_data)
                val = static_cast<uint8_t>(~chip.imr_inv);
            else
                val = chip.read_sel ? chip.isr : static_cast<uint8_t>(chip.irr | chip.level_mask);
            return io_status::ok;
        }
        const uint8_t b = static_cast<uint8_t>(val & 0xffu);
        if (!is_data) {
            if ((b & 0x10u) != 0u) {
                /* ICW1 */
                chip.icw_phase = 1u;
                chip.vector_base = 0u;
                chip.cascade = 0u;
                chip.irr = 0u;
                chip.isr = 0u;
                chip.read_sel = 0u;
                chip.aeoi = false;
                chip.imr_inv = 0xffu; /* IMR cleared to 0 during ICW */
            } else if ((b & 0x08u) != 0u) {
                /* OCW3: IRR / ISR read select */
                if ((b & 0x03u) == 0x02u)
                    chip.read_sel = 0u;
                else if ((b & 0x03u) == 0x03u)
                    chip.read_sel = 1u;
            } else {
                /* OCW2: EOI */
                const uint8_t cmd = static_cast<uint8_t>((b >> 5) & 7u);
                if (cmd == 1u) {
                    /* Non-specific EOI: clear highest-priority (lowest bit) in ISR */
                    for (unsigned bit = 0u; bit < 8u; ++bit) {
                        if ((chip.isr & static_cast<uint8_t>(1u << bit)) != 0u) {
                            chip.isr &= static_cast<uint8_t>(~(1u << bit));
                            if (idx == 0u)
                                ++_pic_eoi_count;
                            break;
                        }
                    }
                } else if (cmd == 3u) {
                    /* Specific EOI */
                    const uint8_t mask = static_cast<uint8_t>(1u << (b & 7u));
                    if (idx == 0u && (chip.isr & mask) != 0u)
                        ++_pic_eoi_count;
                    chip.isr &= static_cast<uint8_t>(~mask);
                }
            }
            return io_status::ok;
        }
        if (chip.icw_phase == 1u) {
            chip.vector_base = b;
            chip.icw_phase = 2u;
        } else if (chip.icw_phase == 2u) {
            chip.cascade = b;
            chip.icw_phase = 3u;
        } else if (chip.icw_phase == 3u) {
            chip.aeoi = (b & 0x02u) != 0u;
            chip.icw_phase = 0u;
        } else {
            chip.imr_inv = static_cast<uint8_t>(~b);
        }
        return io_status::ok;
    }

    io_status pc_firmware::pio_pit(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (width != 1u || port < 0x40u || port > 0x43u)
            return io_status::rejected;
        const uint8_t b = static_cast<uint8_t>(val & 0xffu);
        if (port == 0x43u) {
            if (!write) {
                val = 0xffu;
                return io_status::ok;
            }
            const unsigned ch = (b >> 6) & 3u;
            if (ch >= 3u)
                return io_status::ok; /* Read-back command ignored cleanly */
            auto &c = _pit[ch];
            const uint8_t acc = static_cast<uint8_t>((b >> 4) & 3u);
            if (acc == 0u) {
                /* Counter latch */
                const uint64_t now = sample_ns();
                const uint64_t elapsed = (now >= c.start_ns) ? (now - c.start_ns) : 0u;
                const uint64_t ticks = ns_to_ticks(elapsed, kPitHz);
                const uint32_t period = c.reload ? static_cast<uint32_t>(c.reload) : 65536u;
                const uint32_t rem = period - static_cast<uint32_t>(ticks % period);
                c.latch = static_cast<uint16_t>(rem & 0xffffu);
                c.latched = true;
                c.rw_hi = false;
            } else {
                c.access = acc;
                c.mode = static_cast<uint8_t>((b >> 1) & 7u);
                c.latched = false;
                c.rw_hi = false;
            }
            return io_status::ok;
        }
        auto &c = _pit[port - 0x40u];
        if (write) {
            bool started = false;
            if (c.access == 1u) {
                c.reload = static_cast<uint16_t>((c.reload & 0xff00u) | b);
                c.start_ns = sample_ns();
                c.running = true;
                started = true;
            } else if (c.access == 2u) {
                c.reload = static_cast<uint16_t>((c.reload & 0x00ffu) | (static_cast<uint16_t>(b) << 8));
                c.start_ns = sample_ns();
                c.running = true;
                started = true;
            } else {
                if (!c.rw_hi) {
                    c.reload = static_cast<uint16_t>((c.reload & 0xff00u) | b);
                    c.rw_hi = true;
                } else {
                    c.reload = static_cast<uint16_t>((c.reload & 0x00ffu) | (static_cast<uint16_t>(b) << 8));
                    c.rw_hi = false;
                    c.start_ns = sample_ns();
                    c.running = true;
                    started = true;
                }
            }
            if (started && port == 0x40u)
                _pit0_periods = 0u;
            return io_status::ok;
        }
        uint16_t cur = c.latch;
        if (!c.latched) {
            const uint64_t now = sample_ns();
            const uint64_t elapsed = (now >= c.start_ns) ? (now - c.start_ns) : 0u;
            const uint64_t ticks = ns_to_ticks(elapsed, kPitHz);
            const uint32_t period = c.reload ? static_cast<uint32_t>(c.reload) : 65536u;
            const uint32_t rem = period - static_cast<uint32_t>(ticks % period);
            cur = static_cast<uint16_t>(rem & 0xffffu);
        }
        if (c.access == 1u) {
            val = cur & 0xffu;
            c.latched = false;
        } else if (c.access == 2u) {
            val = (cur >> 8) & 0xffu;
            c.latched = false;
        } else {
            if (!c.rw_hi) {
                val = cur & 0xffu;
                c.rw_hi = true;
            } else {
                val = (cur >> 8) & 0xffu;
                c.rw_hi = false;
                c.latched = false;
            }
        }
        return io_status::ok;
    }

    io_status pc_firmware::pio_port61(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (port != 0x61u || width != 1u)
            return io_status::rejected;
        if (write) {
            const uint8_t b = static_cast<uint8_t>(val & 0x03u);
            if ((b & 1u) != 0u && (_port61 & 1u) == 0u) {
                _pit[2].start_ns = sample_ns();
                _pit[2].running = true;
            }
            _port61 = b;
            return io_status::ok;
        }
        /* Reflect PIT channel 2 output (bit 5) when gate is enabled and elapsed >= reload. */
        uint8_t out = _port61 & 0x03u;
        const auto &c2 = _pit[2];
        if ((out & 1u) != 0u && c2.running) {
            const uint64_t now = sample_ns();
            const uint64_t elapsed = (now >= c2.start_ns) ? (now - c2.start_ns) : 0u;
            const uint64_t ticks = ns_to_ticks(elapsed, kPitHz);
            const uint64_t period = c2.reload ? static_cast<uint64_t>(c2.reload) : UINT64_C(65536);
            if (ticks >= period)
                out |= 0x20u;
        }
        /* Toggle refresh detect bit 4 based on 15 us cadence. */
        if (((sample_ns() / 15000u) & 1u) != 0u)
            out |= 0x10u;
        val = out;
        return io_status::ok;
    }

    io_status pc_firmware::pio_cmos(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (width != 1u || (port != 0x70u && port != 0x71u))
            return io_status::rejected;
        if (port == 0x70u) {
            if (write)
                _cmos_index = static_cast<uint8_t>(val & 0x7fu);
            else
                val = 0xffu;
            return io_status::ok;
        }
        if (write) {
            const uint8_t b = static_cast<uint8_t>(val & 0xffu);
            if (_cmos_index == 0x0bu)
                _cmos_status_b = b;
            else if (_cmos_index == 0x0fu)
                _cmos_shutdown = b;
            return io_status::ok;
        }
        const uint64_t now = sample_ns();
        const uint64_t elapsed_sec = (now >= _origin_ns) ? ((now - _origin_ns) / kNsPerSec) : 0u;
        const uint64_t low_above_16m = (_low_ram_bytes > UINT64_C(0x1000000))
                                           ? ((_low_ram_bytes - UINT64_C(0x1000000)) >> 16)
                                           : 0u;
        const uint64_t high_64k = _high_ram_bytes >> 16;
        uint8_t out = 0u;
        switch (_cmos_index) {
            case 0x00u: out = to_bcd(static_cast<unsigned>(elapsed_sec % 60u)); break;
            case 0x02u: out = to_bcd(static_cast<unsigned>((elapsed_sec / 60u) % 60u)); break;
            case 0x04u: out = to_bcd(static_cast<unsigned>((elapsed_sec / 3600u) % 24u)); break;
            case 0x06u: out = 0x01u; break; /* weekday */
            case 0x07u: out = 0x01u; break; /* day 01 */
            case 0x08u: out = 0x01u; break; /* month 01 */
            case 0x09u: out = 0x26u; break; /* year 26 */
            case 0x0au: out = 0x26u; break; /* Status A: UIP=0, 32.768 kHz */
            case 0x0bu: out = _cmos_status_b ? _cmos_status_b : 0x02u; break;
            case 0x0cu: out = 0x00u; break;
            case 0x0du: out = 0x80u; break; /* VRT=1 */
            case 0x0fu: out = _cmos_shutdown; break;
            case 0x32u: out = 0x20u; break; /* century 20 */
            case 0x34u: out = static_cast<uint8_t>(low_above_16m & 0xffu); break;
            case 0x35u: out = static_cast<uint8_t>((low_above_16m >> 8) & 0xffu); break;
            case 0x5bu: out = static_cast<uint8_t>(high_64k & 0xffu); break;
            case 0x5cu: out = static_cast<uint8_t>((high_64k >> 8) & 0xffu); break;
            case 0x5du: out = static_cast<uint8_t>((high_64k >> 16) & 0xffu); break;
            case 0x5fu: out = static_cast<uint8_t>((_vcpu_count > 0u) ? (_vcpu_count - 1u) : 0u); break;
            default: out = 0u; break;
        }
        val = out;
        return io_status::ok;
    }

    io_status pc_firmware::pio_pm(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (!_pm_enable || (_pmba & 0xfffeu) != 0xb000u)
            return io_status::rejected;
        if (port >= 0xb000u && port < 0xb004u) {
            if ((width != 1u && width != 2u) || (width == 2u && (port & 1u) != 0u))
                return io_status::rejected;
            const bool is_sts = (port < 0xb002u);
            if (!write) {
                val = ((port & 1u) != 0u) ? 0u : (is_sts ? (_pm_tmr_sts ? 1u : 0u) : (_pm_tmr_en ? 1u : 0u));
            } else if ((port & 1u) == 0u) {
                if (is_sts) {
                    if ((val & 1u) != 0u)
                        _pm_tmr_sts = false;
                } else {
                    _pm_tmr_en = (val & 1u) != 0u;
                }
            }
            return io_status::ok;
        }
        if (port == 0xb004u && width == 2u) {
            if (!write) {
                val = _pm_sci_en ? 1u : 0u;
            } else {
                _pm_sci_en = (val & 1u) != 0u;
                if ((val & 0x2000u) != 0u)
                    _pm_poweroff = true;
            }
            return io_status::ok;
        }
        if (port == 0xb008u && width == 4u && !write) {
            val = static_cast<uint32_t>(pm_ticks() & UINT64_C(0x00ffffff));
            return io_status::ok;
        }
        return io_status::rejected;
    }

    io_status pc_firmware::pio_misc(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (port == 0x80u && (width == 1u || width == 2u || width == 4u)) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        if (((port >= 0x2f8u && port <= 0x2ffu) || (port >= 0x3e8u && port <= 0x3efu) ||
             (port >= 0x2e8u && port <= 0x2efu) || port == 0x60u || port == 0x64u) &&
            width == 1u) {
            if (!write)
                val = 0xffu;
            return io_status::ok;
        }
        if (port == 0x402u && width == 1u) {
            if (!write)
                val = 0xe9u; /* QEMU debugcon presence signature */
            return io_status::ok;
        }
        if (port == 0xcf9u && width == 1u) {
            if (!write)
                val = 0u;
            else if ((static_cast<uint8_t>(val) & 0x06u) == 0x06u)
                return io_status::rejected; /* No guest-reset lifecycle exists; do not report a successful reset. */
            return io_status::ok;
        }
        return io_status::rejected;
    }

    io_status pc_firmware::handle_pci_cfg(uint8_t dev_fn, unsigned reg_off, uint8_t width, bool write,
                                          uint64_t &val) noexcept {
        if (width != 1u && width != 2u && width != 4u)
            return io_status::rejected;
        if (reg_off >= 256u || reg_off + width > 256u)
            return io_status::rejected;

        /* 00:00.0: i440FX host bridge */
        if (dev_fn == 0x00u) {
            static constexpr uint8_t kHostBridgeHdr[16] = {
                0x86u, 0x80u, 0x37u, 0x12u, 0x00u, 0x00u, 0x00u, 0x00u,
                0x02u, 0x00u, 0x00u, 0x06u, 0x00u, 0x00u, 0x00u, 0x00u,
            };
            if (write)
                return io_status::ok;
            uint32_t out = 0u;
            for (unsigned i = 0u; i < width; ++i) {
                const unsigned o = reg_off + i;
                const uint8_t b = (o < sizeof(kHostBridgeHdr)) ? kHostBridgeHdr[o] : 0u;
                out |= static_cast<uint32_t>(b) << (i * 8u);
            }
            val = out;
            return io_status::ok;
        }

        /* 00:01.0: PIIX3 ISA bridge (multi-function bit 7 set in header type 0x0e = 0x80) */
        if (dev_fn == 0x08u) {
            static constexpr uint8_t kIsaBridgeHdr[16] = {
                0x86u, 0x80u, 0x00u, 0x70u, 0x07u, 0x00u, 0x00u, 0x02u,
                0x00u, 0x00u, 0x01u, 0x06u, 0x00u, 0x00u, 0x80u, 0x00u,
            };
            if (write)
                return io_status::ok;
            uint32_t out = 0u;
            for (unsigned i = 0u; i < width; ++i) {
                const unsigned o = reg_off + i;
                const uint8_t b = (o < sizeof(kIsaBridgeHdr)) ? kIsaBridgeHdr[o] : 0u;
                out |= static_cast<uint32_t>(b) << (i * 8u);
            }
            val = out;
            return io_status::ok;
        }

        /* 00:01.3: PIIX4 ACPI PM controller */
        if (dev_fn == 0x0bu) {
            static constexpr uint8_t kPiix4PmHdr[16] = {
                0x86u, 0x80u, 0x13u, 0x71u, 0x01u, 0x00u, 0x80u, 0x02u,
                0x03u, 0x00u, 0x80u, 0x06u, 0x00u, 0x00u, 0x00u, 0x00u,
            };
            if (reg_off == 0x40u && width == 4u) {
                if (write)
                    _pmba = (static_cast<uint32_t>(val) & 0x0000ffc0u) | 1u;
                else
                    val = _pmba ? _pmba : 1u;
                return io_status::ok;
            }
            if (reg_off == 0x80u && width == 1u) {
                if (write)
                    _pm_enable = (val & 1u) != 0u;
                else
                    val = _pm_enable ? 1u : 0u;
                return io_status::ok;
            }
            if (write)
                return io_status::ok;
            uint32_t out = 0u;
            for (unsigned i = 0u; i < width; ++i) {
                const unsigned o = reg_off + i;
                const uint8_t b = (o < sizeof(kPiix4PmHdr)) ? kPiix4PmHdr[o] : 0u;
                out |= static_cast<uint32_t>(b) << (i * 8u);
            }
            val = out;
            return io_status::ok;
        }

        return io_status::rejected;
    }

    void pc_firmware::poll_pit0() noexcept {
        const auto &c = _pit[0];
        if (!c.running)
            return;
        const uint64_t now = sample_ns();
        const uint64_t elapsed = (now >= c.start_ns) ? (now - c.start_ns) : 0u;
        const uint64_t ticks = ns_to_ticks(elapsed, kPitHz);
        const uint64_t period = c.reload ? static_cast<uint64_t>(c.reload) : UINT64_C(65536);
        const uint64_t periods = ticks / period;
        if (periods > _pit0_periods) {
            _pit0_periods = periods;
            _pic[0].irr |= 1u;
            /* Also pulse IOAPIC pin 2 (ACPI IRQ0 -> GSI 2 override) and pin 0. */
            set_irq_level(2u, true);
            set_irq_level(2u, false);
            if (c.mode == 0u || c.mode == 4u)
                _pit[0].running = false;
        }
    }

    void pc_firmware::poll_hpet() noexcept {
        if (_pm_enable && (_pmba & 0xfffeu) == 0xb000u) {
            const uint64_t ticks = pm_ticks();
            if ((ticks >> 23) != (_pm_last_ticks >> 23))
                _pm_tmr_sts = true;
            _pm_last_ticks = ticks;
            set_irq_level(9u, _pm_sci_en && _pm_tmr_en && _pm_tmr_sts);
        }
        if (!_hpet_enabled || !_hpet_t0_armed)
            return;
        const uint64_t now_ticks = hpet_ticks();
        if (now_ticks < _hpet_t0_deadline)
            return;
        const uint64_t step = (_hpet_t0_periodic && _hpet_t0_period) ? _hpet_t0_period : (UINT64_C(1) << 32);
        _hpet_t0_deadline += ((now_ticks - _hpet_t0_deadline) / step + 1u) * step;
        _hpet_t0_cmp = static_cast<uint32_t>(_hpet_t0_deadline);
        ++_hpet_expirations;
        if (_hpet_t0_int_en) {
            if (_hpet_t0_level) {
                if ((_hpet_status & 1u) == 0u) {
                    _hpet_status |= 1u;
                    set_irq_level(3u, true);
                }
            } else {
                set_irq_level(3u, true);
                set_irq_level(3u, false);
            }
        }
    }

    void pc_firmware::set_irq_level(uint8_t irq, bool high) noexcept {
        if (irq < 8u) {
            const uint8_t bit = static_cast<uint8_t>(1u << irq);
            if (high)
                _pic[0].level_mask |= bit;
            else
                _pic[0].level_mask &= static_cast<uint8_t>(~bit);
        }
        if (irq < kIoapicPins) {
            auto &p = _ioapic_pins[irq];
            const bool asserted = high;
            const bool rising = asserted && !p.asserted;
            p.asserted = asserted;
            const bool level = (p.low & UINT32_C(0x8000)) != 0u;
            if (level) {
                if (asserted)
                    ioapic_try_deliver(irq);
            } else if (rising) {
                ioapic_try_deliver(irq);
            }
        }
    }

    void pc_firmware::ioapic_eoi(uint8_t vec) noexcept {
        for (unsigned i = 0u; i < kIoapicPins; ++i) {
            auto &p = _ioapic_pins[i];
            if (p.remote_irr && static_cast<uint8_t>(p.low & 0xffu) == vec) {
                p.remote_irr = false;
                if (p.asserted)
                    ioapic_try_deliver(i);
            }
        }
    }

    io_status pc_firmware::mmio_ioapic(uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
        if (gpa < UINT64_C(0xfec00000) || gpa >= UINT64_C(0xfec01000) || width != 4u || (gpa & 3u) != 0u)
            return io_status::rejected;
        const uint32_t off = static_cast<uint32_t>(gpa - UINT64_C(0xfec00000));
        if (off == 0x00u) {
            if (write)
                _ioapic_sel = static_cast<uint8_t>(val & 0xffu);
            else
                val = _ioapic_sel;
            return io_status::ok;
        }
        if (off != 0x10u) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        const unsigned reg = _ioapic_sel;
        if (reg == 0u) {
            if (write)
                _ioapic_id = static_cast<uint32_t>(val & UINT32_C(0x0f000000));
            else
                val = _ioapic_id;
            return io_status::ok;
        }
        if (reg == 1u) {
            if (!write)
                val = UINT32_C(0x00170011);
            return io_status::ok;
        }
        if (reg == 2u) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        if (reg >= 0x10u && reg < 0x10u + 2u * kIoapicPins) {
            const unsigned pin = (reg - 0x10u) / 2u;
            auto &p = _ioapic_pins[pin];
            if ((reg & 1u) == 0u) {
                if (write) {
                    const uint32_t low = static_cast<uint32_t>(val) & ~UINT32_C(0x5000);
                    p.low = low;
                    if ((p.low & UINT32_C(0x8000)) != 0u && p.asserted)
                        ioapic_try_deliver(pin);
                } else {
                    val = p.low | (p.remote_irr ? UINT32_C(0x4000) : 0u);
                }
            } else {
                if (write)
                    p.high = static_cast<uint32_t>(val);
                else
                    val = p.high;
            }
            return io_status::ok;
        }
        if (!write)
            val = 0u;
        return io_status::ok;
    }

    io_status pc_firmware::mmio_hpet(uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
        if (gpa < UINT64_C(0xfed00000) || gpa >= UINT64_C(0xfed01000) || (width != 4u && width != 8u) ||
            (gpa & (width - 1u)) != 0u)
            return io_status::rejected;
        const uint32_t off = static_cast<uint32_t>(gpa - UINT64_C(0xfed00000));
        const uint64_t count = hpet_ticks();
        poll_hpet();
        switch (off) {
            case 0x00u:
                if (!write) {
                    val = UINT64_C(0x80860201);
                    if (width == 8u)
                        val |= UINT64_C(100000000) << 32;
                }
                return io_status::ok;
            case 0x04u:
                if (!write)
                    val = UINT64_C(100000000); /* 100 ns = 10 MHz */
                return io_status::ok;
            case 0x20u:
                if (write) {
                    ++_hpet_status_writes;
                    _hpet_last_status_write = val;
                    if ((val & _hpet_status & 1u) != 0u)
                        ++_hpet_status_clears;
                    _hpet_status &= ~val;
                    if ((val & 1u) != 0u)
                        set_irq_level(3u, false);
                } else {
                    ++_hpet_status_reads;
                    val = _hpet_status;
                }
                return io_status::ok;
            case 0x10u:
                if (write) {
                    _hpet_count = count;
                    _hpet_start_ns = sample_ns();
                    _hpet_enabled = (val & 1u) != 0u;
                } else {
                    val = _hpet_enabled ? 1u : 0u;
                }
                return io_status::ok;
            case 0xf0u:
                if (write) {
                    _hpet_count = static_cast<uint32_t>(val);
                    _hpet_start_ns = sample_ns();
                    if (_hpet_t0_armed) {
                        const uint32_t cur32 = static_cast<uint32_t>(_hpet_count);
                        const uint32_t delta = _hpet_t0_cmp - cur32;
                        _hpet_t0_deadline = _hpet_count + (delta ? delta : UINT64_C(0x100000000));
                    }
                } else {
                    val = (width == 8u) ? count : static_cast<uint32_t>(count);
                }
                return io_status::ok;
            case 0x100u:
                if (write) {
                    _hpet_t0_level = (val & 2u) != 0u;
                    _hpet_t0_int_en = (val & 4u) != 0u;
                    _hpet_t0_periodic = (val & 8u) != 0u;
                    _hpet_t0_set_val = _hpet_t0_periodic && ((val & 64u) != 0u);
                } else {
                    const uint32_t cfg = (3u << 9) | 0x10u | (_hpet_t0_level ? 2u : 0u) |
                                         (_hpet_t0_int_en ? 4u : 0u) | (_hpet_t0_periodic ? 8u : 0u) |
                                         (_hpet_t0_set_val ? 64u : 0u);
                    val = cfg | ((width == 8u) ? (UINT64_C(8) << 32) : 0u);
                }
                return io_status::ok;
            case 0x104u:
                if (!write)
                    val = 8u; /* IRQ 3 route capability. */
                return io_status::ok;
            case 0x108u:
                if (write) {
                    const uint32_t v32 = static_cast<uint32_t>(val);
                    if (!_hpet_t0_periodic || _hpet_t0_set_val || !_hpet_t0_armed) {
                        _hpet_t0_cmp = v32;
                        const uint32_t delta = v32 - static_cast<uint32_t>(count);
                        _hpet_t0_deadline = count + (delta ? delta : (UINT64_C(1) << 32));
                        _hpet_t0_armed = true;
                    }
                    if (_hpet_t0_periodic)
                        _hpet_t0_period = v32;
                    _hpet_t0_set_val = false;
                } else {
                    val = _hpet_t0_cmp;
                }
                return io_status::ok;
            case 0x128u:
            case 0x148u: {
                const unsigned idx = (off - 0x108u) / 32u;
                if (write)
                    _hpet_cmp[idx] = static_cast<uint32_t>(val);
                else
                    val = _hpet_cmp[idx];
                return io_status::ok;
            }
            default:
                if (!write)
                    val = 0u;
                return io_status::ok;
        }
    }

    bool pc_firmware::has_pending_irq() const noexcept {
        const auto &c = _pic[0];
        if (c.icw_phase != 0u || c.vector_base < 32u)
            return false;
        const uint8_t imr = static_cast<uint8_t>(~c.imr_inv);
        const uint8_t req = static_cast<uint8_t>((c.irr | c.level_mask) & ~imr & ~c.isr);
        return req != 0u;
    }

    bool pc_firmware::pop_irq(uint8_t &out_vec) noexcept {
        auto &c = _pic[0];
        if (c.icw_phase != 0u || c.vector_base < 32u)
            return false;
        const uint8_t imr = static_cast<uint8_t>(~c.imr_inv);
        const uint8_t req = static_cast<uint8_t>((c.irr | c.level_mask) & ~imr & ~c.isr);
        if (req == 0u)
            return false;
        for (unsigned bit = 0u; bit < 8u; ++bit) {
            const uint8_t mask = static_cast<uint8_t>(1u << bit);
            if ((req & mask) != 0u) {
                c.irr &= static_cast<uint8_t>(~mask);
                if (!c.aeoi)
                    c.isr |= mask;
                out_vec = static_cast<uint8_t>(c.vector_base + bit);
                return true;
            }
        }
        return false;
    }

    io_status pc_firmware::cb_pic(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_pic(port, width, write, val);
    }
    io_status pc_firmware::cb_pit(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_pit(port, width, write, val);
    }
    io_status pc_firmware::cb_port61(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_port61(port, width, write, val);
    }
    io_status pc_firmware::cb_cmos(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_cmos(port, width, write, val);
    }
    io_status pc_firmware::cb_pm(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_pm(port, width, write, val);
    }
    io_status pc_firmware::cb_misc(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->pio_misc(port, width, write, val);
    }
    io_status pc_firmware::cb_ioapic(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->mmio_ioapic(gpa, width, write, val);
    }
    io_status pc_firmware::cb_hpet(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
        return static_cast<pc_firmware *>(ctx)->mmio_hpet(gpa, width, write, val);
    }

    bool pc_firmware::register_on(bus &b) noexcept {
        static constexpr dev_ops kPicOps{.pio_tx = &pc_firmware::cb_pic};
        static constexpr dev_ops kPitOps{.pio_tx = &pc_firmware::cb_pit};
        static constexpr dev_ops kPort61Ops{.pio_tx = &pc_firmware::cb_port61};
        static constexpr dev_ops kCmosOps{.pio_tx = &pc_firmware::cb_cmos};
        static constexpr dev_ops kPmOps{.pio_tx = &pc_firmware::cb_pm};
        static constexpr dev_ops kMiscOps{.pio_tx = &pc_firmware::cb_misc};
        static constexpr dev_ops kIoapicOps{.mmio_tx = &pc_firmware::cb_ioapic};
        static constexpr dev_ops kHpetOps{.mmio_tx = &pc_firmware::cb_hpet};
        struct range {
            uint16_t base;
            uint16_t len;
            const dev_ops *ops;
        };
        const range ranges[] = {
            {0x0020u, 2u, &kPicOps},
            {0x00a0u, 2u, &kPicOps},
            {0x0040u, 4u, &kPitOps},
            {0x0061u, 1u, &kPort61Ops},
            {0x0070u, 2u, &kCmosOps},
            {0x0080u, 1u, &kMiscOps},
            {0x0402u, 1u, &kMiscOps},
            {0xb000u, 12u, &kPmOps},
            {0x02f8u, 8u, &kMiscOps},
            {0x03e8u, 8u, &kMiscOps},
            {0x02e8u, 8u, &kMiscOps},
            {0x0060u, 1u, &kMiscOps},
            {0x0064u, 1u, &kMiscOps},
        };
        _reg_mask = 0u;
        _mmio_reg_mask = 0u;
        for (size_t i = 0u; i < sizeof(ranges) / sizeof(ranges[0]); ++i) {
            if (!b.register_pio(ranges[i].base, ranges[i].len, this, ranges[i].ops)) {
                unregister_from(b);
                return false;
            }
            _reg_mask |= static_cast<uint16_t>(1u << i);
        }
        if (!b.register_mmio(UINT64_C(0xfec00000), 4096u, this, &kIoapicOps)) {
            unregister_from(b);
            return false;
        }
        _mmio_reg_mask |= 1u;
        if (!b.register_mmio(UINT64_C(0xfed00000), 4096u, this, &kHpetOps)) {
            unregister_from(b);
            return false;
        }
        _mmio_reg_mask |= 2u;
        return true;
    }

    void pc_firmware::unregister_from(bus &b) noexcept {
        if ((_mmio_reg_mask & 2u) != 0u) {
            (void)b.unregister_mmio(UINT64_C(0xfed00000), 4096u, this);
            _mmio_reg_mask &= static_cast<uint8_t>(~2u);
        }
        if ((_mmio_reg_mask & 1u) != 0u) {
            (void)b.unregister_mmio(UINT64_C(0xfec00000), 4096u, this);
            _mmio_reg_mask &= static_cast<uint8_t>(~1u);
        }
        struct range {
            uint16_t base;
            uint16_t len;
        };
        static constexpr range ranges[] = {
            {0x0020u, 2u},
            {0x00a0u, 2u},
            {0x0040u, 4u},
            {0x0061u, 1u},
            {0x0070u, 2u},
            {0x0080u, 1u},
            {0x0402u, 1u},
            {0xb000u, 12u},
            {0x02f8u, 8u},
            {0x03e8u, 8u},
            {0x02e8u, 8u},
            {0x0060u, 1u},
            {0x0064u, 1u},
        };
        for (size_t i = sizeof(ranges) / sizeof(ranges[0]); i > 0u; --i) {
            const size_t idx = i - 1u;
            if ((_reg_mask & static_cast<uint16_t>(1u << idx)) != 0u) {
                (void)b.unregister_pio(ranges[idx].base, ranges[idx].len, this);
                _reg_mask &= static_cast<uint16_t>(~(1u << idx));
            }
        }
    }

}  // namespace syle::vm_devices
