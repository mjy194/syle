#ifndef SYLE_VM_PLAT_CONF_H
#define SYLE_VM_PLAT_CONF_H

#include <stdint.h>

namespace syle::vm_devices {

    /* Per-VM virtual PC platform description shared by platform devices and ACPI tables. */
    struct plat_conf {
            uint32_t cpu_count{1u};
            uint64_t lapic_base{0xfee00000ULL};
            uint64_t ioapic_base{0xfec00000ULL};
            uint64_t hpet_base{0xfed00000ULL};
            uint32_t pm1a_evt_blk{0xb000u};
            uint32_t pm1a_cnt_blk{0xb004u};
            uint32_t pm_tmr_blk{0xb008u};
            uint16_t sci_irq{9u};
            uint8_t pit_irq{};
            uint8_t pit_gsi{2u};
            uint64_t pit_frequency_hz{UINT64_C(1193182)};
            uint64_t pm_timer_frequency_hz{UINT64_C(3579545)};

            uint8_t ioapic_id{};
            uint32_t ioapic_pin_count{24u};
            uint32_t ioapic_version{0x00170011u};

            uint64_t hpet_period_fs{UINT64_C(100000000)};
            uint64_t hpet_capabilities{UINT64_C(0x80860201)};
            uint8_t hpet_timer0_irq{3u};
            uint8_t hpet_timer0_minimum_tick{8u};
            uint16_t hpet_minimum_tick{128u};

            uint8_t host_bridge_devfn{};
            uint8_t isa_bridge_devfn{0x08u};
            uint8_t piix4_pm_devfn{0x0bu};
            uint16_t pci_vendor_id{0x8086u};
            uint16_t i440fx_device_id{0x1237u};
            uint16_t piix3_isa_device_id{0x7000u};
            uint16_t piix4_pm_device_id{0x7113u};
            uint16_t piix3_command{0x0007u};
            uint16_t piix3_status{0x0200u};
            uint16_t piix4_command{0x0001u};
            uint16_t piix4_status{0x0280u};
            uint8_t piix3_revision{};
            uint8_t piix4_revision{3u};
            uint8_t host_bridge_revision{2u};

            [[nodiscard]] constexpr bool valid() const noexcept {
                constexpr uint32_t kMaximumIoapicPins = 24u;
                constexpr uint32_t kMaximumIoPort = 0xffffu;
                constexpr uint16_t kMaximumSciIrq = 15u;
                constexpr uint32_t kPmEventBlockBytes = 4u;
                constexpr uint32_t kPmControlBlockBytes = 2u;
                constexpr uint32_t kPmTimerBlockBytes = 4u;
                constexpr uint64_t kPageSize = 4096u;
                constexpr uint64_t kPageMask = kPageSize - 1u;
                constexpr uint64_t kMaximumMadtAddress = UINT32_MAX;
                constexpr uint64_t kMaximumHpetPeriodFs = UINT32_MAX;
                const auto page_range_valid = [=](uint64_t base) constexpr noexcept {
                    return (base & kPageMask) == 0u && base <= UINT64_MAX - (kPageSize - 1u);
                };
                const auto overlaps = [=](uint64_t a, uint64_t a_size, uint64_t b, uint64_t b_size) constexpr noexcept {
                    return a < b + b_size && b < a + a_size;
                };
                constexpr uint64_t kPicMasterBase = 0x20u, kPicMasterSize = 2u;
                constexpr uint64_t kPicSlaveBase = 0xa0u, kPicSlaveSize = 2u;
                constexpr uint64_t kPitBase = 0x40u, kPitSize = 4u;
                constexpr uint64_t kCmosBase = 0x70u, kCmosSize = 2u;
                constexpr uint64_t kPostBase = 0x80u, kPostSize = 1u;
                constexpr uint64_t kDebugBase = 0x402u, kDebugSize = 1u;
                constexpr uint64_t kResetBase = 0xcf9u, kResetSize = 1u;
                constexpr uint64_t kUart2Base = 0x2f8u, kUart3Base = 0x3e8u, kUart4Base = 0x2e8u;
                constexpr uint64_t kUartSize = 8u;
                constexpr uint64_t kUart1Base = 0x3f8u;
                constexpr uint64_t kKbdDataBase = 0x60u, kKbdDataSize = 1u;
                constexpr uint64_t kKbdStatusBase = 0x64u, kKbdStatusSize = 1u;
                const uint64_t evt = pm1a_evt_blk, cnt = pm1a_cnt_blk, timer = pm_tmr_blk;
                const auto conflicts_fixed = [&](uint64_t base, uint64_t size) constexpr noexcept {
                    return overlaps(base, size, kPicMasterBase, kPicMasterSize) ||
                           overlaps(base, size, kPicSlaveBase, kPicSlaveSize) ||
                           overlaps(base, size, kPitBase, kPitSize) || overlaps(base, size, kCmosBase, kCmosSize) ||
                           overlaps(base, size, kPostBase, kPostSize) || overlaps(base, size, kDebugBase, kDebugSize) ||
                           overlaps(base, size, kResetBase, kResetSize) ||
                           overlaps(base, size, kUart1Base, kUartSize) || overlaps(base, size, kUart2Base, kUartSize) ||
                           overlaps(base, size, kUart3Base, kUartSize) || overlaps(base, size, kUart4Base, kUartSize) ||
                           overlaps(base, size, kKbdDataBase, kKbdDataSize) ||
                           overlaps(base, size, kKbdStatusBase, kKbdStatusSize);
                };
                return ioapic_pin_count != 0u && ioapic_pin_count <= kMaximumIoapicPins && hpet_timer0_irq < 32u &&
                       hpet_timer0_irq < ioapic_pin_count && pit_gsi < ioapic_pin_count && sci_irq <= UINT8_MAX &&
                       sci_irq < ioapic_pin_count && sci_irq <= kMaximumSciIrq && lapic_base <= kMaximumMadtAddress &&
                       (lapic_base & kPageMask) == 0u && ioapic_base <= kMaximumMadtAddress &&
                       page_range_valid(ioapic_base) && page_range_valid(hpet_base) &&
                       !overlaps(ioapic_base, kPageSize, hpet_base, kPageSize) &&
                       !overlaps(lapic_base, kPageSize, ioapic_base, kPageSize) &&
                       !overlaps(lapic_base, kPageSize, hpet_base, kPageSize) && hpet_period_fs != 0u &&
                       hpet_period_fs <= kMaximumHpetPeriodFs && pm1a_evt_blk <= kMaximumIoPort &&
                       kPmEventBlockBytes - 1u <= kMaximumIoPort - pm1a_evt_blk && pm1a_cnt_blk <= kMaximumIoPort &&
                       kPmControlBlockBytes - 1u <= kMaximumIoPort - pm1a_cnt_blk && pm_tmr_blk <= kMaximumIoPort &&
                       kPmTimerBlockBytes - 1u <= kMaximumIoPort - pm_tmr_blk &&
                       !overlaps(evt, kPmEventBlockBytes, cnt, kPmControlBlockBytes) &&
                       !overlaps(evt, kPmEventBlockBytes, timer, kPmTimerBlockBytes) &&
                       !overlaps(cnt, kPmControlBlockBytes, timer, kPmTimerBlockBytes) &&
                       !conflicts_fixed(evt, kPmEventBlockBytes) && !conflicts_fixed(cnt, kPmControlBlockBytes) &&
                       !conflicts_fixed(timer, kPmTimerBlockBytes);
            }
    };

}  // namespace syle::vm_devices

#endif /* SYLE_VM_PLAT_CONF_H */
