#include "pc_firmware.hpp"

#include "../bus.hpp"
#include "../irq/vlapic.hpp"

namespace syle::vm_devices {

    namespace {
        constexpr uint64_t kNsPerSec = UINT64_C(1000000000);

        /* Guest-visible PC platform map and register definitions. Keep values grouped by
         * device so accesses can be reviewed against the corresponding hardware contract. */
        namespace ioapic {
            constexpr uint32_t kWindowSize = 4096u;
            constexpr uint32_t kSelectOffset = 0x00u;
            constexpr uint32_t kWindowOffset = 0x10u;
            constexpr uint32_t kIdRegister = 0u;
            constexpr uint32_t kVersionRegister = 1u;
            constexpr uint32_t kArbitrationRegister = 2u;
            constexpr uint32_t kRedirectionBase = 0x10u;
            constexpr uint32_t kRedirectionStride = 2u;
            constexpr uint32_t kRedirectionMask = UINT32_C(0x00010000);
            constexpr uint32_t kRedirectionTriggerLevel = UINT32_C(0x00008000);
            constexpr uint32_t kRedirectionRemoteIrr = UINT32_C(0x00004000);
            constexpr uint32_t kRedirectionDeliveryStatus = UINT32_C(0x00002000);
            constexpr uint32_t kRedirectionLogicalDest = UINT32_C(0x00000800);
            constexpr uint32_t kRedirectionVectorMask = UINT32_C(0x000000ff);
            constexpr uint32_t kIdMask = UINT32_C(0x0f000000);
        }  // namespace ioapic

        namespace hpet {
            constexpr uint32_t kWindowSize = 4096u;
            constexpr uint32_t kCapabilities = 0x00u;
            constexpr uint32_t kConfiguration = 0x10u;
            constexpr uint32_t kInterruptStatus = 0x20u;
            constexpr uint32_t kMainCounter = 0xf0u;
            constexpr uint32_t kTimer0Configuration = 0x100u;
            constexpr uint32_t kTimer0Route = 0x104u;
            constexpr uint32_t kTimer0Comparator = 0x108u;
            constexpr uint64_t kTickNs = 100u;
            constexpr uint64_t kTimer0LevelStatus = UINT64_C(1);
            constexpr uint32_t kTimer0Level = 1u << 1;
            constexpr uint32_t kTimer0InterruptEnable = 1u << 2;
            constexpr uint32_t kTimer0Periodic = 1u << 3;
            constexpr uint32_t kTimer0SetValue = 1u << 6;
            constexpr uint32_t kTimer0RouteMask = 7u << 9;
        }  // namespace hpet

        namespace pm {
            constexpr uint16_t kBaseMask = 0xfffeu;
            constexpr uint16_t kConfigBaseMask = 0x0000ffc0u;
            constexpr uint16_t kEnableOffset = 0x02u;
            constexpr uint16_t kControlOffset = 0x04u;
            constexpr uint64_t kPoweroffBit = UINT64_C(0x2000);
            constexpr uint64_t kTimerMask = UINT64_C(0x00ffffff);
            constexpr uint64_t kTimerOverflowPeriod = UINT64_C(1) << 23;
        }  // namespace pm

        namespace pci {
            constexpr unsigned kVendorIdOffset = 0x00u;
            constexpr unsigned kDeviceIdOffset = 0x02u;
            constexpr unsigned kCommandOffset = 0x04u;
            constexpr unsigned kStatusOffset = 0x06u;
            constexpr unsigned kRevisionOffset = 0x08u;
            constexpr unsigned kProgrammingInterfaceOffset = 0x09u;
            constexpr unsigned kSubclassOffset = 0x0au;
            constexpr unsigned kClassCodeOffset = 0x0bu;
            constexpr unsigned kHeaderTypeOffset = 0x0eu;
            constexpr unsigned kPmBaseRegister = 0x40u;
            constexpr unsigned kPmEnableRegister = 0x80u;
            constexpr uint8_t kPciBridgeClass = 0x06u;
            constexpr uint8_t kHostBridgeSubclass = 0x00u;
            constexpr uint8_t kIsaBridgeSubclass = 0x01u;
            constexpr uint8_t kPmControllerSubclass = 0x80u;
            constexpr uint8_t kMultifunctionHeader = 0x80u;
        }  // namespace pci

        struct pci_config_field {
                uint8_t offset;
                uint8_t width;
                uint32_t value;
        };

        constexpr pci_config_field kI440FxHeader[] = {
            {pci::kVendorIdOffset, 2u, 0u},
            {pci::kDeviceIdOffset, 2u, 0u},
            {pci::kCommandOffset, 2u, 0u},
            {pci::kStatusOffset, 2u, 0u},
            {pci::kRevisionOffset, 1u, 0u},
            {pci::kProgrammingInterfaceOffset, 1u, 0u},
            {pci::kSubclassOffset, 1u, pci::kHostBridgeSubclass},
            {pci::kClassCodeOffset, 1u, pci::kPciBridgeClass},
            {pci::kHeaderTypeOffset, 1u, 0u},
        };
        constexpr pci_config_field kPiix3IsaHeader[] = {
            {pci::kVendorIdOffset, 2u, 0u},
            {pci::kDeviceIdOffset, 2u, 0u},
            {pci::kCommandOffset, 2u, 0u},
            {pci::kStatusOffset, 2u, 0u},
            {pci::kRevisionOffset, 1u, 0u},
            {pci::kProgrammingInterfaceOffset, 1u, 0u},
            {pci::kSubclassOffset, 1u, pci::kIsaBridgeSubclass},
            {pci::kClassCodeOffset, 1u, pci::kPciBridgeClass},
            {pci::kHeaderTypeOffset, 1u, pci::kMultifunctionHeader},
        };
        constexpr pci_config_field kPiix4PmHeader[] = {
            {pci::kVendorIdOffset, 2u, 0u},
            {pci::kDeviceIdOffset, 2u, 0u},
            {pci::kCommandOffset, 2u, 0u},
            {pci::kStatusOffset, 2u, 0u},
            {pci::kRevisionOffset, 1u, 0u},
            {pci::kProgrammingInterfaceOffset, 1u, 0u},
            {pci::kSubclassOffset, 1u, pci::kPmControllerSubclass},
            {pci::kClassCodeOffset, 1u, pci::kPciBridgeClass},
            {pci::kHeaderTypeOffset, 1u, 0u},
        };

        uint32_t read_pci_header(const pci_config_field *fields, size_t field_count, unsigned offset, uint8_t width,
                                 uint16_t vendor_id, uint16_t device_id, uint16_t command, uint16_t status,
                                 uint8_t revision) noexcept {
            uint32_t result = 0u;
            for (unsigned byte_index = 0u; byte_index < width; ++byte_index) {
                const unsigned byte_offset = offset + byte_index;
                uint8_t byte = 0u;
                for (size_t i = 0u; i < field_count; ++i) {
                    const auto &field = fields[i];
                    if (byte_offset >= field.offset &&
                        byte_offset < static_cast<unsigned>(field.offset) + field.width) {
                        const unsigned shift = (byte_offset - field.offset) * 8u;
                        uint32_t value = field.value;
                        if (field.offset == pci::kVendorIdOffset)
                            value = vendor_id;
                        else if (field.offset == pci::kDeviceIdOffset)
                            value = device_id;
                        else if (field.offset == pci::kCommandOffset)
                            value = command;
                        else if (field.offset == pci::kStatusOffset)
                            value = status;
                        else if (field.offset == pci::kRevisionOffset)
                            value = revision;
                        byte = static_cast<uint8_t>(value >> shift);
                        break;
                    }
                }
                result |= static_cast<uint32_t>(byte) << (byte_index * 8u);
            }
            return result;
        }

        namespace legacy_io {
            constexpr uint16_t kPost = 0x80u;
            constexpr uint16_t kDebugcon = 0x402u;
            constexpr uint8_t kDebugconSignature = 0xe9u;
            constexpr uint16_t kResetControl = 0xcf9u;
            constexpr uint8_t kResetRequestMask = 0x06u;
            constexpr uint8_t kResetRequestValue = 0x06u;
            constexpr uint16_t kUart2Base = 0x2f8u;
            constexpr uint16_t kUart3Base = 0x3e8u;
            constexpr uint16_t kUart4Base = 0x2e8u;
            constexpr uint16_t kUartRangeSize = 8u;
            constexpr uint16_t kKeyboardData = 0x60u;
            constexpr uint16_t kKeyboardStatus = 0x64u;
            constexpr uint8_t kUnimplementedRead = 0xffu;
        }  // namespace legacy_io

        namespace pic {
            constexpr uint16_t kMasterCommand = 0x20u;
            constexpr uint16_t kMasterData = 0x21u;
            constexpr uint16_t kSlaveCommand = 0xa0u;
            constexpr uint16_t kSlaveData = 0xa1u;
            constexpr uint8_t kInitCommandMask = 0x10u;
            constexpr uint8_t kReadSelectCommand = 0x08u;
            constexpr uint8_t kReadSelectMask = 0x03u;
            constexpr uint8_t kReadIrr = 0x02u;
            constexpr uint8_t kReadIsr = 0x03u;
            constexpr uint8_t kEoiShift = 5u;
            constexpr uint8_t kNonspecificEoi = 1u;
            constexpr uint8_t kSpecificEoi = 3u;
            constexpr uint8_t kAeoI = 0x02u;
            constexpr uint8_t kAllMasked = 0xffu;
            constexpr unsigned kIrqCount = 8u;
            constexpr unsigned kCascade = 2u;
            constexpr unsigned kNoIrq = 2u * kIrqCount;
            constexpr uint8_t kVectorMinimum = 32u;
        }  // namespace pic

        namespace pit {
            constexpr uint16_t kChannel0 = 0x40u;
            constexpr uint16_t kCommand = 0x43u;
            constexpr uint8_t kChannelSelectShift = 6u;
            constexpr uint8_t kChannelSelectMask = 0x03u;
            constexpr uint8_t kReadBackChannel = 3u;
            constexpr uint8_t kAccessShift = 4u;
            constexpr uint8_t kAccessMask = 0x03u;
            constexpr uint8_t kLatchCount = 0u;
            constexpr uint8_t kLowByte = 1u;
            constexpr uint8_t kHighByte = 2u;
            constexpr uint8_t kModeShift = 1u;
            constexpr uint8_t kModeMask = 0x07u;
            constexpr uint32_t kCounterModulus = 65536u;
        }  // namespace pit

        namespace rtc {
            constexpr uint16_t kIndexPort = 0x70u;
            constexpr uint16_t kDataPort = 0x71u;
            constexpr uint8_t kIndexMask = 0x7fu;
            constexpr uint8_t kSeconds = 0x00u;
            constexpr uint8_t kMinutes = 0x02u;
            constexpr uint8_t kHours = 0x04u;
            constexpr uint8_t kWeekday = 0x06u;
            constexpr uint8_t kDay = 0x07u;
            constexpr uint8_t kMonth = 0x08u;
            constexpr uint8_t kYear = 0x09u;
            constexpr uint8_t kStatusA = 0x0au;
            constexpr uint8_t kStatusB = 0x0bu;
            constexpr uint8_t kStatusC = 0x0cu;
            constexpr uint8_t kStatusD = 0x0du;
            constexpr uint8_t kShutdownStatus = 0x0fu;
            constexpr uint8_t kCentury = 0x32u;
            constexpr uint8_t kExtendedMemoryLow = 0x34u;
            constexpr uint8_t kExtendedMemoryHigh = 0x35u;
            constexpr uint8_t kMemoryAbove16MiBLow = 0x5bu;
            constexpr uint8_t kMemoryAbove16MiBHigh = 0x5cu;
            constexpr uint8_t kMemoryAbove16MiBUpper = 0x5du;
            constexpr uint8_t kProcessorCountMinusOne = 0x5fu;
            constexpr uint64_t k16MiB = UINT64_C(0x1000000);
            constexpr uint64_t kMemoryUnitBytes = UINT64_C(65536);
            constexpr uint8_t kStatusB24Hour = 0x02u;
            constexpr uint8_t kValidRam = 0x80u;
            constexpr uint8_t kDefaultDay = 1u;
            constexpr uint8_t kDefaultMonth = 1u;
            constexpr uint8_t kDefaultYear = 0x26u;
            constexpr uint8_t kDefaultCentury = 0x20u;
            constexpr uint8_t kStatusAValue = 0x26u;  // UIP clear; divider/rate-select encoding.
        }  // namespace rtc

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
        if (_initialized || _reg_mask != 0u || _mmio_reg_mask != 0u)
            return;
        *this = pc_firmware{};
        _initialized = true;
        _platform = cfg.platform;
        _platform_valid = _platform.valid();
        _low_ram_bytes = cfg.low_ram_bytes;
        _high_ram_bytes = cfg.high_ram_bytes;
        _vcpu_count = cfg.vcpu_count ? cfg.vcpu_count : 1u;
        _clock_ctx = cfg.clock_ctx;
        _now_ns = cfg.now_ns;
        _irq_ctx = cfg.irq_ctx;
        _ioapic_deliver = cfg.ioapic_deliver;
        _origin_ns = sample_ns();
        _cmos_status_b = rtc::kStatusB24Hour;
        _pmba = 0x1u;      /* PMBA I/O-space indicator; decode is disabled until PCI enable. */
        _pm_sci_en = true; /* FADT SMI_CMD=0: hardware starts in ACPI mode */
        _ioapic_id = (static_cast<uint32_t>(_platform.ioapic_id) << 24) & ioapic::kIdMask;
        const unsigned ioapic_pins =
            (_platform.ioapic_pin_count < kIoapicPins) ? _platform.ioapic_pin_count : kIoapicPins;
        for (unsigned i = 0u; i < ioapic_pins; ++i)
            _ioapic_pins[i].low = ioapic::kRedirectionMask;
    }

    void pc_firmware::reset() noexcept {
        if (_reg_mask != 0u || _mmio_reg_mask != 0u)
            return;
        *this = pc_firmware{};
    }

    uint64_t pc_firmware::sample_ns() const noexcept {
        return _now_ns ? _now_ns(_clock_ctx) : 0u;
    }

    uint64_t pc_firmware::pm_ticks() const noexcept {
        const uint64_t now = sample_ns();
        const uint64_t elapsed = (now >= _origin_ns) ? (now - _origin_ns) : 0u;
        return ns_to_ticks(elapsed, _platform.pm_timer_frequency_hz);
    }

    uint64_t pc_firmware::hpet_ticks() const noexcept {
        uint64_t count = _hpet_count;
        if (_hpet_enabled) {
            const uint64_t now = sample_ns();
            const uint64_t elapsed = (now >= _hpet_start_ns) ? (now - _hpet_start_ns) : 0u;
            const uint64_t tick_ns = (_platform.hpet_period_fs / UINT64_C(1000000))
                                         ? (_platform.hpet_period_fs / UINT64_C(1000000))
                                         : hpet::kTickNs;
            count += elapsed / tick_ns;
        }
        return count;
    }

    void pc_firmware::ioapic_try_deliver(unsigned pin) noexcept {
        if (pin >= _platform.ioapic_pin_count || pin >= kIoapicPins || !_ioapic_deliver)
            return;
        auto &p = _ioapic_pins[pin];
        if ((p.low & ioapic::kRedirectionMask) != 0u)
            return;
        const uint8_t vec = static_cast<uint8_t>(p.low & ioapic::kRedirectionVectorMask);
        if (vec < 32u)
            return;
        const bool level = (p.low & ioapic::kRedirectionTriggerLevel) != 0u;
        if (level && (!p.asserted || p.remote_irr))
            return;
        const bool logical = (p.low & ioapic::kRedirectionLogicalDest) != 0u;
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
        if (port == 0x4d0u || port == 0x4d1u) {
            // IRQ 0, 1, 2, 8 and 13 are permanently edge-triggered.
            auto &chip = _pic[port & 1u];
            if (write) {
                chip.elcr = static_cast<uint8_t>(val & ((port & 1u) ? 0xdeu : 0xf8u));
                // A level input follows the pin immediately. Changing back to
                // edge mode must not synthesize a transition on a held pin.
                chip.edges &= static_cast<uint8_t>(~chip.elcr);
            } else {
                val = chip.elcr;
            }
            return io_status::ok;
        }
        const bool is_data = port == pic::kMasterData || port == pic::kSlaveData;
        if (!is_data && port != pic::kMasterCommand && port != pic::kSlaveCommand)
            return io_status::rejected;
        const unsigned idx = (port >= pic::kSlaveCommand) ? 1u : 0u;
        auto &chip = _pic[idx];
        if (!write) {
            if (is_data)
                val = static_cast<uint8_t>(~chip.imr_inv);
            else if (chip.read_sel)
                val = chip.isr;
            else
                val = idx ? chip.irr() : master_irr(_pic[1].select(_pic[1].irr()));
            return io_status::ok;
        }
        const uint8_t b = static_cast<uint8_t>(val & 0xffu);
        if (!is_data) {
            if ((b & pic::kInitCommandMask) != 0u) {
                /* ICW1 */
                chip.icw_phase = 1u;
                chip.vector_base = 0u;
                chip.cascade = 0u;
                chip.edges = 0u;
                chip.isr = 0u;
                chip.read_sel = 0u;
                chip.aeoi = false;
                chip.imr_inv = pic::kAllMasked; /* IMR cleared to 0 during ICW */
            } else if ((b & pic::kReadSelectCommand) != 0u) {
                /* OCW3: IRR / ISR read select */
                if ((b & pic::kReadSelectMask) == pic::kReadIrr)
                    chip.read_sel = 0u;
                else if ((b & pic::kReadSelectMask) == pic::kReadIsr)
                    chip.read_sel = 1u;
            } else {
                /* OCW2: EOI */
                const uint8_t cmd = static_cast<uint8_t>(b >> pic::kEoiShift);
                if (cmd == pic::kNonspecificEoi) {
                    /* Non-specific EOI: clear highest-priority (lowest bit) in ISR */
                    for (unsigned bit = 0u; bit < pic::kIrqCount; ++bit) {
                        if ((chip.isr & static_cast<uint8_t>(1u << bit)) != 0u) {
                            chip.isr &= static_cast<uint8_t>(~(1u << bit));
                            if (idx == 0u)
                                ++_pic_eoi_count;
                            break;
                        }
                    }
                } else if (cmd == pic::kSpecificEoi) {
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
            chip.aeoi = (b & pic::kAeoI) != 0u;
            chip.icw_phase = 0u;
        } else {
            chip.imr_inv = static_cast<uint8_t>(~b);
        }
        return io_status::ok;
    }

    io_status pc_firmware::pio_pit(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (width != 1u || port < pit::kChannel0 || port > pit::kCommand)
            return io_status::rejected;
        const uint8_t b = static_cast<uint8_t>(val & 0xffu);
        if (port == pit::kCommand) {
            if (!write) {
                val = 0xffu;
                return io_status::ok;
            }
            const unsigned ch = (b >> pit::kChannelSelectShift) & pit::kChannelSelectMask;
            if (ch == pit::kReadBackChannel)
                return io_status::ok; /* Read-back command ignored cleanly */
            auto &c = _pit[ch];
            const uint8_t acc = static_cast<uint8_t>((b >> pit::kAccessShift) & pit::kAccessMask);
            if (acc == pit::kLatchCount) {
                /* Counter latch */
                const uint64_t now = sample_ns();
                const uint64_t elapsed = (now >= c.start_ns) ? (now - c.start_ns) : 0u;
                const uint64_t ticks = ns_to_ticks(elapsed, _platform.pit_frequency_hz);
                const uint32_t period = c.reload ? static_cast<uint32_t>(c.reload) : pit::kCounterModulus;
                const uint32_t rem = period - static_cast<uint32_t>(ticks % period);
                c.latch = static_cast<uint16_t>(rem & 0xffffu);
                c.latched = true;
                c.rw_hi = false;
            } else {
                c.access = acc;
                c.mode = static_cast<uint8_t>((b >> pit::kModeShift) & pit::kModeMask);
                c.latched = false;
                c.rw_hi = false;
            }
            return io_status::ok;
        }
        auto &c = _pit[port - pit::kChannel0];
        if (write) {
            bool started = false;
            if (c.access == pit::kLowByte) {
                c.reload = static_cast<uint16_t>((c.reload & 0xff00u) | b);
                c.start_ns = sample_ns();
                c.running = true;
                started = true;
            } else if (c.access == pit::kHighByte) {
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
            if (started && port == pit::kChannel0)
                _pit0_periods = 0u;
            return io_status::ok;
        }
        uint16_t cur = c.latch;
        if (!c.latched) {
            const uint64_t now = sample_ns();
            const uint64_t elapsed = (now >= c.start_ns) ? (now - c.start_ns) : 0u;
            const uint64_t ticks = ns_to_ticks(elapsed, _platform.pit_frequency_hz);
            const uint32_t period = c.reload ? static_cast<uint32_t>(c.reload) : pit::kCounterModulus;
            const uint32_t rem = period - static_cast<uint32_t>(ticks % period);
            cur = static_cast<uint16_t>(rem & 0xffffu);
        }
        if (c.access == pit::kLowByte) {
            val = cur & 0xffu;
            c.latched = false;
        } else if (c.access == pit::kHighByte) {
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
            const uint64_t ticks = ns_to_ticks(elapsed, _platform.pit_frequency_hz);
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
        if (width != 1u || (port != rtc::kIndexPort && port != rtc::kDataPort))
            return io_status::rejected;
        if (port == rtc::kIndexPort) {
            if (write)
                _cmos_index = static_cast<uint8_t>(val & rtc::kIndexMask);
            else
                val = 0xffu;
            return io_status::ok;
        }
        if (write) {
            const uint8_t b = static_cast<uint8_t>(val & 0xffu);
            if (_cmos_index == rtc::kStatusB)
                _cmos_status_b = b;
            else if (_cmos_index == rtc::kShutdownStatus)
                _cmos_shutdown = b;
            return io_status::ok;
        }
        const uint64_t now = sample_ns();
        const uint64_t elapsed_sec = (now >= _origin_ns) ? ((now - _origin_ns) / kNsPerSec) : 0u;
        const uint64_t low_above_16m =
            (_low_ram_bytes > rtc::k16MiB) ? ((_low_ram_bytes - rtc::k16MiB) / rtc::kMemoryUnitBytes) : 0u;
        const uint64_t high_64k = _high_ram_bytes / rtc::kMemoryUnitBytes;
        uint8_t out = 0u;
        switch (_cmos_index) {
            case rtc::kSeconds:
                out = to_bcd(static_cast<unsigned>(elapsed_sec % 60u));
                break;
            case rtc::kMinutes:
                out = to_bcd(static_cast<unsigned>((elapsed_sec / 60u) % 60u));
                break;
            case rtc::kHours:
                out = to_bcd(static_cast<unsigned>((elapsed_sec / 3600u) % 24u));
                break;
            case rtc::kWeekday:
                out = rtc::kDefaultDay;
                break;
            case rtc::kDay:
                out = rtc::kDefaultDay;
                break;
            case rtc::kMonth:
                out = rtc::kDefaultMonth;
                break;
            case rtc::kYear:
                out = rtc::kDefaultYear;
                break;
            case rtc::kStatusA:
                out = rtc::kStatusAValue;
                break;
            case rtc::kStatusB:
                out = _cmos_status_b ? _cmos_status_b : rtc::kStatusB24Hour;
                break;
            case rtc::kStatusC:
                out = 0u;
                break;
            case rtc::kStatusD:
                out = rtc::kValidRam;
                break;
            case rtc::kShutdownStatus:
                out = _cmos_shutdown;
                break;
            case rtc::kCentury:
                out = rtc::kDefaultCentury;
                break;
            case rtc::kExtendedMemoryLow:
                out = static_cast<uint8_t>(low_above_16m & 0xffu);
                break;
            case rtc::kExtendedMemoryHigh:
                out = static_cast<uint8_t>((low_above_16m >> 8) & 0xffu);
                break;
            case rtc::kMemoryAbove16MiBLow:
                out = static_cast<uint8_t>(high_64k & 0xffu);
                break;
            case rtc::kMemoryAbove16MiBHigh:
                out = static_cast<uint8_t>((high_64k >> 8) & 0xffu);
                break;
            case rtc::kMemoryAbove16MiBUpper:
                out = static_cast<uint8_t>((high_64k >> 16) & 0xffu);
                break;
            case rtc::kProcessorCountMinusOne:
                out = static_cast<uint8_t>((_vcpu_count > 0u) ? (_vcpu_count - 1u) : 0u);
                break;
            default:
                out = 0u;
                break;
        }
        val = out;
        return io_status::ok;
    }

    io_status pc_firmware::pio_pm(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (!_pm_enable || (_pmba & pm::kBaseMask) != _platform.pm1a_evt_blk)
            return io_status::rejected;
        if (port >= _platform.pm1a_evt_blk && port < _platform.pm1a_evt_blk + pm::kControlOffset) {
            if ((width != 1u && width != 2u) || (width == 2u && (port & 1u) != 0u))
                return io_status::rejected;
            const bool is_sts = (port < _platform.pm1a_evt_blk + pm::kEnableOffset);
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
        if (port == _platform.pm1a_cnt_blk && width == 2u) {
            if (!write) {
                val = _pm_sci_en ? 1u : 0u;
            } else {
                _pm_sci_en = (val & 1u) != 0u;
                if ((val & pm::kPoweroffBit) != 0u)
                    _pm_poweroff = true;
            }
            return io_status::ok;
        }
        if (port == _platform.pm_tmr_blk && width == 4u && !write) {
            val = static_cast<uint32_t>(pm_ticks() & pm::kTimerMask);
            return io_status::ok;
        }
        return io_status::rejected;
    }

    io_status pc_firmware::pio_misc(uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        if (port == legacy_io::kPost && (width == 1u || width == 2u || width == 4u)) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        if (((port >= legacy_io::kUart2Base && port < legacy_io::kUart2Base + legacy_io::kUartRangeSize) ||
             (port >= legacy_io::kUart3Base && port < legacy_io::kUart3Base + legacy_io::kUartRangeSize) ||
             (port >= legacy_io::kUart4Base && port < legacy_io::kUart4Base + legacy_io::kUartRangeSize) ||
             port == legacy_io::kKeyboardData || port == legacy_io::kKeyboardStatus) &&
            width == 1u) {
            if (!write)
                val = legacy_io::kUnimplementedRead;
            return io_status::ok;
        }
        if (port == legacy_io::kDebugcon && width == 1u) {
            if (!write)
                val = legacy_io::kDebugconSignature;
            return io_status::ok;
        }
        if (port == legacy_io::kResetControl && width == 1u) {
            if (!write)
                val = 0u;
            else if ((static_cast<uint8_t>(val) & legacy_io::kResetRequestMask) == legacy_io::kResetRequestValue)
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
        if (dev_fn == _platform.host_bridge_devfn) {
            if (write)
                return io_status::ok;
            val = read_pci_header(kI440FxHeader, sizeof(kI440FxHeader) / sizeof(kI440FxHeader[0]), reg_off, width,
                                  _platform.pci_vendor_id, _platform.i440fx_device_id, 0u, 0u,
                                  _platform.host_bridge_revision);
            return io_status::ok;
        }

        /* 00:01.0: PIIX3 ISA bridge (multi-function bit 7 set in header type 0x0e = 0x80) */
        if (dev_fn == _platform.isa_bridge_devfn) {
            if (write)
                return io_status::ok;
            val = read_pci_header(kPiix3IsaHeader, sizeof(kPiix3IsaHeader) / sizeof(kPiix3IsaHeader[0]), reg_off, width,
                                  _platform.pci_vendor_id, _platform.piix3_isa_device_id, _platform.piix3_command,
                                  _platform.piix3_status, _platform.piix3_revision);
            return io_status::ok;
        }

        /* 00:01.3: PIIX4 ACPI PM controller */
        if (dev_fn == _platform.piix4_pm_devfn) {
            if (reg_off == pci::kPmBaseRegister && width == 4u) {
                if (write)
                    _pmba = (static_cast<uint32_t>(val) & pm::kConfigBaseMask) | 1u;
                else
                    val = _pmba ? _pmba : 1u;
                return io_status::ok;
            }
            if (reg_off == pci::kPmEnableRegister && width == 1u) {
                if (write)
                    _pm_enable = (val & 1u) != 0u;
                else
                    val = _pm_enable ? 1u : 0u;
                return io_status::ok;
            }
            if (write)
                return io_status::ok;
            val = read_pci_header(kPiix4PmHeader, sizeof(kPiix4PmHeader) / sizeof(kPiix4PmHeader[0]), reg_off, width,
                                  _platform.pci_vendor_id, _platform.piix4_pm_device_id, _platform.piix4_command,
                                  _platform.piix4_status, _platform.piix4_revision);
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
        const uint64_t ticks = ns_to_ticks(elapsed, _platform.pit_frequency_hz);
        const uint64_t period = c.reload ? static_cast<uint64_t>(c.reload) : UINT64_C(65536);
        const uint64_t periods = ticks / period;
        if (periods > _pit0_periods) {
            _pit0_periods = periods;
            // The ACPI override maps ISA IRQ0 to an IOAPIC pin only. PIC
            // IRQ2 is the slave connection, never a second PIT interrupt.
            _pic[0].edges |= 1u;
            set_ioapic_level(_platform.pit_gsi, true);
            set_ioapic_level(_platform.pit_gsi, false);
            if (c.mode == 0u || c.mode == 4u)
                _pit[0].running = false;
        }
    }

    void pc_firmware::poll_hpet() noexcept {
        if (_pm_enable && (_pmba & pm::kBaseMask) == _platform.pm1a_evt_blk) {
            const uint64_t ticks = pm_ticks();
            if ((ticks / pm::kTimerOverflowPeriod) != (_pm_last_ticks / pm::kTimerOverflowPeriod))
                _pm_tmr_sts = true;
            _pm_last_ticks = ticks;
            set_irq_level(static_cast<uint8_t>(_platform.sci_irq), _pm_sci_en && _pm_tmr_en && _pm_tmr_sts);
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
                if ((_hpet_status & hpet::kTimer0LevelStatus) == 0u) {
                    _hpet_status |= hpet::kTimer0LevelStatus;
                    set_irq_level(_platform.hpet_timer0_irq, true);
                }
            } else {
                set_irq_level(_platform.hpet_timer0_irq, true);
                set_irq_level(_platform.hpet_timer0_irq, false);
            }
        }
    }

    void pc_firmware::set_irq_level(uint8_t irq, bool high) noexcept {
        if (irq < pic::kNoIrq && irq != pic::kCascade) {
            auto &chip = _pic[irq / pic::kIrqCount];
            const auto bit = static_cast<uint8_t>(1u << (irq % pic::kIrqCount));
            if (high) {
                if (!(bit & (chip.asserted | chip.elcr)))
                    chip.edges |= bit;
                chip.asserted |= bit;
            } else {
                chip.asserted &= static_cast<uint8_t>(~bit);
            }
        }
        set_ioapic_level(irq, high);
    }

    void pc_firmware::set_ioapic_level(uint8_t irq, bool high) noexcept {
        if (irq < _platform.ioapic_pin_count && irq < kIoapicPins) {
            auto &p = _ioapic_pins[irq];
            const bool asserted = high;
            const bool rising = asserted && !p.asserted;
            p.asserted = asserted;
            const bool level = (p.low & ioapic::kRedirectionTriggerLevel) != 0u;
            if (level) {
                if (asserted)
                    ioapic_try_deliver(irq);
            } else if (rising) {
                ioapic_try_deliver(irq);
            }
        }
    }

    void pc_firmware::ioapic_eoi(uint8_t vec) noexcept {
        const unsigned ioapic_pins =
            (_platform.ioapic_pin_count < kIoapicPins) ? _platform.ioapic_pin_count : kIoapicPins;
        for (unsigned i = 0u; i < ioapic_pins; ++i) {
            auto &p = _ioapic_pins[i];
            if (p.remote_irr && static_cast<uint8_t>(p.low & ioapic::kRedirectionVectorMask) == vec) {
                p.remote_irr = false;
                if (p.asserted)
                    ioapic_try_deliver(i);
            }
        }
    }

    io_status pc_firmware::mmio_ioapic(uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
        if (gpa < _platform.ioapic_base || gpa >= _platform.ioapic_base + ioapic::kWindowSize || width != 4u ||
            (gpa & 3u) != 0u)
            return io_status::rejected;
        const uint32_t off = static_cast<uint32_t>(gpa - _platform.ioapic_base);
        if (off == ioapic::kSelectOffset) {
            if (write)
                _ioapic_sel = static_cast<uint8_t>(val & 0xffu);
            else
                val = _ioapic_sel;
            return io_status::ok;
        }
        if (off != ioapic::kWindowOffset) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        const unsigned reg = _ioapic_sel;
        if (reg == ioapic::kIdRegister) {
            if (write)
                _ioapic_id = static_cast<uint32_t>(val & ioapic::kIdMask);
            else
                val = _ioapic_id;
            return io_status::ok;
        }
        if (reg == ioapic::kVersionRegister) {
            if (!write)
                val = _platform.ioapic_version;
            return io_status::ok;
        }
        if (reg == ioapic::kArbitrationRegister) {
            if (!write)
                val = 0u;
            return io_status::ok;
        }
        if (reg >= ioapic::kRedirectionBase &&
            reg < ioapic::kRedirectionBase +
                      ioapic::kRedirectionStride *
                          ((_platform.ioapic_pin_count < kIoapicPins) ? _platform.ioapic_pin_count : kIoapicPins)) {
            const unsigned pin = (reg - ioapic::kRedirectionBase) / ioapic::kRedirectionStride;
            auto &p = _ioapic_pins[pin];
            if ((reg & 1u) == 0u) {
                if (write) {
                    const uint32_t low = static_cast<uint32_t>(val) &
                                         ~(ioapic::kRedirectionDeliveryStatus | ioapic::kRedirectionRemoteIrr);
                    p.low = low;
                    if ((p.low & ioapic::kRedirectionTriggerLevel) != 0u && p.asserted)
                        ioapic_try_deliver(pin);
                } else {
                    val = p.low | (p.remote_irr ? ioapic::kRedirectionRemoteIrr : 0u);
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
        if (gpa < _platform.hpet_base || gpa >= _platform.hpet_base + hpet::kWindowSize ||
            (width != 4u && width != 8u) || (gpa & (width - 1u)) != 0u)
            return io_status::rejected;
        const uint32_t off = static_cast<uint32_t>(gpa - _platform.hpet_base);
        const uint64_t count = hpet_ticks();
        poll_hpet();
        switch (off) {
            case hpet::kCapabilities:
                if (!write) {
                    val = _platform.hpet_capabilities;
                    if (width == 8u)
                        val |= _platform.hpet_period_fs << 32;
                }
                return io_status::ok;
            case hpet::kCapabilities + 4u:  // Upper half of the capability/period register.
                if (!write)
                    val = _platform.hpet_period_fs;
                return io_status::ok;
            case hpet::kInterruptStatus:
                if (write) {
                    ++_hpet_status_writes;
                    _hpet_last_status_write = val;
                    if ((val & _hpet_status & hpet::kTimer0LevelStatus) != 0u)
                        ++_hpet_status_clears;
                    _hpet_status &= ~val;
                    if ((val & hpet::kTimer0LevelStatus) != 0u)
                        set_irq_level(_platform.hpet_timer0_irq, false);
                } else {
                    ++_hpet_status_reads;
                    val = _hpet_status;
                }
                return io_status::ok;
            case hpet::kConfiguration:
                if (write) {
                    _hpet_count = count;
                    _hpet_start_ns = sample_ns();
                    _hpet_enabled = (val & 1u) != 0u;
                } else {
                    val = _hpet_enabled ? 1u : 0u;
                }
                return io_status::ok;
            case hpet::kMainCounter:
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
            case hpet::kTimer0Configuration:
                if (write) {
                    _hpet_t0_level = (val & hpet::kTimer0Level) != 0u;
                    _hpet_t0_int_en = (val & hpet::kTimer0InterruptEnable) != 0u;
                    _hpet_t0_periodic = (val & hpet::kTimer0Periodic) != 0u;
                    _hpet_t0_set_val = _hpet_t0_periodic && ((val & hpet::kTimer0SetValue) != 0u);
                } else {
                    const uint32_t cfg = hpet::kTimer0RouteMask | 0x10u | (_hpet_t0_level ? hpet::kTimer0Level : 0u) |
                                         (_hpet_t0_int_en ? hpet::kTimer0InterruptEnable : 0u) |
                                         (_hpet_t0_periodic ? hpet::kTimer0Periodic : 0u) |
                                         (_hpet_t0_set_val ? hpet::kTimer0SetValue : 0u);
                    val =
                        cfg | ((width == 8u) ? (static_cast<uint64_t>(_platform.hpet_timer0_minimum_tick) << 32) : 0u);
                }
                return io_status::ok;
            case hpet::kTimer0Route:
                if (!write)
                    val = (_platform.hpet_timer0_irq < 32u) ? (UINT32_C(1) << _platform.hpet_timer0_irq) : 0u;
                return io_status::ok;
            case hpet::kTimer0Comparator:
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
            case hpet::kTimer0Comparator + 32u:
            case hpet::kTimer0Comparator + 64u: {
                const unsigned idx = (off - hpet::kTimer0Comparator) / 32u;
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

    unsigned pc_firmware::pic_chip::select(uint8_t requests) const noexcept {
        if (icw_phase || vector_base < pic::kVectorMinimum)
            return pic::kIrqCount;
        // Fixed priority. Only lines above the highest in-service request
        // may interrupt. Masking never discards a pending edge.
        for (unsigned line = 0; line < pic::kIrqCount; ++line) {
            const auto bit = 1u << line;
            if (isr & bit) break;
            if (requests & imr_inv & bit) return line;
        }
        return pic::kIrqCount;
    }

    void pc_firmware::pic_chip::acknowledge(unsigned line) noexcept {
        const auto bit = static_cast<uint8_t>(1u << line);
        edges &= static_cast<uint8_t>(~bit);
        if (!aeoi) isr |= bit;
    }

    uint8_t pc_firmware::master_irr(unsigned slave_line) const noexcept {
        constexpr uint8_t link = 1u << pic::kCascade;
        const bool connected = (_pic[0].cascade & link) && (_pic[1].cascade & 7u) == pic::kCascade;
        return _pic[0].irr() | (connected && slave_line < pic::kIrqCount ? link : 0u);
    }

    unsigned pc_firmware::pending_irq() const noexcept {
        const unsigned slave = _pic[1].select(_pic[1].irr());
        const unsigned master = _pic[0].select(master_irr(slave));
        if (master == pic::kIrqCount) return pic::kNoIrq;
        return master == pic::kCascade ? pic::kIrqCount + slave : master;
    }

    bool pc_firmware::has_pending_irq() const noexcept {
        return pending_irq() != pic::kNoIrq;
    }

    bool pc_firmware::pop_irq(uint8_t &out_vec, vlapic *target) noexcept {
        const unsigned irq = pending_irq();
        if (irq == pic::kNoIrq) return false;
        const unsigned line = irq % pic::kIrqCount;
        auto &chip = _pic[irq / pic::kIrqCount];
        const auto vec = static_cast<uint8_t>(chip.vector_base + line);
        // Only a manual master EOI is forwarded to the BSP LAPIC, including
        // on a cascade where the slave can have a different ICW4 setting.
        if (target && !target->inject_pic(vec, _pic[0].aeoi)) return false;
        if (irq >= pic::kIrqCount) _pic[0].acknowledge(pic::kCascade);
        chip.acknowledge(line);
        out_vec = vec;
        return true;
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
        if (!_platform_valid || _reg_mask != 0u || _mmio_reg_mask != 0u)
            return false;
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
            {static_cast<uint16_t>(_platform.pm1a_evt_blk), 4u, &kPmOps},
            {static_cast<uint16_t>(_platform.pm1a_cnt_blk), 2u, &kPmOps},
            {static_cast<uint16_t>(_platform.pm_tmr_blk), 4u, &kPmOps},
            {0x02f8u, 8u, &kMiscOps},
            {0x03e8u, 8u, &kMiscOps},
            {0x02e8u, 8u, &kMiscOps},
            {0x0060u, 1u, &kMiscOps},
            {0x0064u, 1u, &kMiscOps},
            {0x04d0u, 2u, &kPicOps},
        };
        for (size_t i = 0u; i < sizeof(ranges) / sizeof(ranges[0]); ++i) {
            if (!b.register_pio(ranges[i].base, ranges[i].len, this, ranges[i].ops)) {
                unregister_from(b);
                return false;
            }
            _reg_mask |= static_cast<uint16_t>(1u << i);
        }
        if (!b.register_mmio(_platform.ioapic_base, ioapic::kWindowSize, this, &kIoapicOps)) {
            unregister_from(b);
            return false;
        }
        _mmio_reg_mask |= 1u;
        if (!b.register_mmio(_platform.hpet_base, hpet::kWindowSize, this, &kHpetOps)) {
            unregister_from(b);
            return false;
        }
        _mmio_reg_mask |= 2u;
        return true;
    }

    void pc_firmware::unregister_from(bus &b) noexcept {
        if ((_mmio_reg_mask & 2u) != 0u) {
            if (b.unregister_mmio(_platform.hpet_base, hpet::kWindowSize, this))
                _mmio_reg_mask &= static_cast<uint8_t>(~2u);
        }
        if ((_mmio_reg_mask & 1u) != 0u) {
            if (b.unregister_mmio(_platform.ioapic_base, ioapic::kWindowSize, this))
                _mmio_reg_mask &= static_cast<uint8_t>(~1u);
        }

        struct range {
                uint16_t base;
                uint16_t len;
        };

        const range ranges[] = {
            {0x0020u, 2u},
            {0x00a0u, 2u},
            {0x0040u, 4u},
            {0x0061u, 1u},
            {0x0070u, 2u},
            {0x0080u, 1u},
            {0x0402u, 1u},
            {static_cast<uint16_t>(_platform.pm1a_evt_blk), 4u},
            {static_cast<uint16_t>(_platform.pm1a_cnt_blk), 2u},
            {static_cast<uint16_t>(_platform.pm_tmr_blk), 4u},
            {0x02f8u, 8u},
            {0x03e8u, 8u},
            {0x02e8u, 8u},
            {0x0060u, 1u},
            {0x0064u, 1u},
            {0x04d0u, 2u},
        };
        for (size_t i = sizeof(ranges) / sizeof(ranges[0]); i > 0u; --i) {
            const size_t idx = i - 1u;
            if ((_reg_mask & static_cast<uint16_t>(1u << idx)) != 0u) {
                if (b.unregister_pio(ranges[idx].base, ranges[idx].len, this))
                    _reg_mask &= static_cast<uint16_t>(~(1u << idx));
            }
        }
        if (_reg_mask == 0u && _mmio_reg_mask == 0u)
            _initialized = false;
    }

}  // namespace syle::vm_devices
