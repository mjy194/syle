#ifndef SYLE_KRNL_SYNC_PCI_CFG_HPP
#define SYLE_KRNL_SYNC_PCI_CFG_HPP

#include <cstdint>

#include "spinlock.hpp"

namespace krnl::sync {

    // Shared PCI configuration-space lock (rank 2) used by both krnl/devices/dev.cpp
    // and krnl/mem/vtd_iommu.cpp to serialize 0xcf8/0xcfc I/O and ECAM cache updates
    // without introducing a cyclic dependency from krnl/mem to krnl/devices.
    inline constinit irq_spinlock<lock_rank::pci_cfg> g_pci_cfg_lock{};

    [[nodiscard]] inline uint32_t pci_legacy_rd32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
        irq_lock_guard guard(g_pci_cfg_lock);
#ifdef SYLE_KERNEL
        const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                              (static_cast<uint32_t>(dev & 31u) << 11u) |
                              (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
        uint32_t out = 0xffffffffu;
        __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
        __asm__ volatile("inl %1, %0" : "=a"(out) : "Nd"(static_cast<uint16_t>(0xcfcu)));
        return out;
#else
        (void)bus;
        (void)dev;
        (void)fn;
        (void)off;
        return 0xffffffffu;
#endif
    }

    inline void pci_legacy_wr32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t val) noexcept {
        irq_lock_guard guard(g_pci_cfg_lock);
#ifdef SYLE_KERNEL
        const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                              (static_cast<uint32_t>(dev & 31u) << 11u) |
                              (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
        __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
        __asm__ volatile("outl %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu)));
#else
        (void)bus;
        (void)dev;
        (void)fn;
        (void)off;
        (void)val;
#endif
    }

    inline void pci_legacy_wr16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) noexcept {
        irq_lock_guard guard(g_pci_cfg_lock);
#ifdef SYLE_KERNEL
        const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                              (static_cast<uint32_t>(dev & 31u) << 11u) |
                              (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
        __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
        __asm__ volatile("outw %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu + (off & 2u))));
#else
        (void)bus;
        (void)dev;
        (void)fn;
        (void)off;
        (void)val;
#endif
    }

}  // namespace krnl::sync

#endif /* SYLE_KRNL_SYNC_PCI_CFG_HPP */
