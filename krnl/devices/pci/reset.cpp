#include "reset.hpp"
#include "function.hpp"

namespace krnl::pci {
    void wake_to_d0(const pci_cfg_ops &ops, uint8_t bus, uint8_t dev, uint8_t fn) noexcept {
        if (!ops.read32 || !ops.write16)
            return;
        const uint8_t pm = find_cap(ops, bus, dev, fn, 1u);
        if (!pm || pm > 0xf8u)
            return;
        const uint8_t offset = pm + 4u;
        const auto pmcsr = static_cast<uint16_t>(ops.read32(ops.ctx, bus, dev, fn, offset));
        if ((pmcsr & 3u) != 0u) {
            ops.write16(ops.ctx, bus, dev, fn, offset, static_cast<uint16_t>(pmcsr & ~0x8003u));
            for (unsigned i = 0; i < 200000u; ++i)
                __asm__ volatile("pause" ::: "memory");
        }
    }

    [[nodiscard]] bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept {
        if (!base || (reinterpret_cast<uintptr_t>(base) & 3u) || bar_size < 0x20u) return false;
        uint8_t caplen = base[0];
        if (caplen & 3u) return false;
        uint32_t hccparams1 = *reinterpret_cast<volatile uint32_t *>(base + 0x10u);
        uint32_t xecp = (hccparams1 >> 16) * 4u;
        for (unsigned n = 0; xecp && xecp + 8u <= bar_size && n < 64u; n++) {
            uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + xecp);
            if ((v & 0xffu) == 1u) {
                if (v & (1u << 16)) {
                    *reinterpret_cast<volatile uint32_t *>(base + xecp) = v | (1u << 24);
                    for (unsigned i = 0; i < 2000000u; i++) {
                        if (!(*reinterpret_cast<volatile uint32_t *>(base + xecp) & (1u << 16))) break;
                        __asm__ volatile("pause" ::: "memory");
                    }
                }
                if (*reinterpret_cast<volatile uint32_t *>(base + xecp) & (1u << 16)) return false;
                *reinterpret_cast<volatile uint32_t *>(base + xecp + 4u) = 0u;
                break;
            }
            uint32_t next = ((v >> 8) & 0xffu) * 4u;
            if (!next) break;
            xecp += next;
        }
        if (caplen >= 0x20u && caplen + 0x20u <= bar_size) {
            volatile uint32_t *usbcmd = reinterpret_cast<volatile uint32_t *>(base + caplen);
            volatile uint32_t *usbsts = reinterpret_cast<volatile uint32_t *>(base + caplen + 4u);
            *usbcmd = *usbcmd & ~1u;
            for (unsigned i = 0; i < 2000000u; i++) {
                if (*usbsts & 1u) break;
                __asm__ volatile("pause" ::: "memory");
            }
            if (!(*usbsts & 1u)) return false;
            *usbcmd = *usbcmd | 2u; /* HCRST */
            for (unsigned i = 0; i < 5000000u; i++) {
                if (!(*usbcmd & 2u) && !(*usbsts & (1u << 11))) break;
                __asm__ volatile("pause" ::: "memory");
            }
        }
        return caplen >= 0x20u && caplen + 0x20u <= bar_size &&
               !(*reinterpret_cast<volatile uint32_t *>(base + caplen) & 2u) &&
               !(*reinterpret_cast<volatile uint32_t *>(base + caplen + 4u) & (1u << 11));
    }

    [[nodiscard]] bool quiesce_device(const pci_cfg_ops &ops,
                        uint8_t bus, uint8_t dev, uint8_t fn,
                        uint8_t msi_cap, uint8_t msix_cap,
                        unsigned max_polls) noexcept {
        if (!ops.read32 || !ops.write16)
            return false;
        mask_interrupts(ops, bus, dev, fn, msi_cap, msix_cap);
        ops.write16(ops.ctx, bus, dev, fn, 4u, 0x402u);
        if ((read16(ops, bus, dev, fn, 4u) & 7u) != 2u ||
            (msi_cap && (read16(ops, bus, dev, fn, msi_cap + 2u) & 1u)) ||
            (msix_cap && (read16(ops, bus, dev, fn, msix_cap + 2u) & 0xc000u) != 0x4000u))
            return false;
        const uint8_t cap = find_cap(ops, bus, dev, fn, 0x10u);
        if (cap > 0xf4u)
            return false;
        if (cap) {
            unsigned poll = 0;
            while (read16(ops, bus, dev, fn, static_cast<uint8_t>(cap + 10u)) & 0x20u) {
                if (++poll >= max_polls)
                    return false;
                __asm__ volatile("pause" ::: "memory");
            }
        }
        return true;
    }


    bool function::quiesce(unsigned polls) noexcept {
        if (!_held)
            return false;
        // A sizing write still awaiting readback must not become decodable.
        if (_bar_reg && !restore_bar())
            return false;
        wake_to_d0(_cfg, _bdf.bus, _bdf.dev, _bdf.fn);
        if (_saved.pm_cap && (read32(_saved.pm_cap + 4u) & 3u))
            return false;
        return quiesce_device(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _saved.msi_cap, _saved.msix_cap, polls);
    }
}  // namespace krnl::pci
