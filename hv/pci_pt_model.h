#ifndef SYLE_PCI_PT_MODEL_H
#define SYLE_PCI_PT_MODEL_H
#include <stdbool.h>
#include <stdint.h>
struct pci_pt_bar {
    uint64_t host, size, guest, mapped;
    uint32_t flags;
    bool io, wide, high, probe;
    volatile uint8_t *va;
};
/* Decode a BAR only after probing both halves with decoding disabled. */
static inline bool pci_pt_bar_decode(uint32_t lo, uint32_t hi, uint32_t ml,
                                     uint32_t mh, struct pci_pt_bar *b) {
    b->host = 0; b->size = 0; b->guest = 0; b->mapped = 0;
    b->flags = 0; b->io = false; b->wide = false; b->high = false; b->probe = false; b->va = 0;
    bool io = lo & 1u, wide = !io && (lo & 6u) == 4u;
    if (!io && (lo & 6u) && !wide) return false;
    uint64_t mask = ml & (io ? ~3u : ~15u);
    if (!mask && (!wide || !mh)) return true;
    if (wide) mask |= (uint64_t)mh << 32;
    uint64_t size = wide ? ~mask + 1 : (uint32_t)(~(uint32_t)mask + 1u);
    uint64_t host = (lo & (io ? ~3u : ~15u)) | (wide ? (uint64_t)hi << 32 : 0);
    if (!size || (size & (size - 1)) || !host || (host & (size - 1))) return false;
    if (io && (size > 0x10000 || host > 0x10000 - size)) return false;
    if (!io && (size > 0x20000000 || host > UINT64_MAX - size)) return false;
    b->host = host; b->size = size; b->flags = lo & (io ? 3u : 15u); b->io = io; b->wide = wide;
    return true;
}
static inline uint32_t pci_pt_bar_read(const struct pci_pt_bar bars[6], unsigned i) {
    if (i >= 6) return 0;
    bool high = bars[i].high;
    const struct pci_pt_bar *b = &bars[high ? i-1 : i];
    if (!b->size) return 0;
    uint64_t value = bars[i].probe ? ~(b->size - 1) : b->guest;
    return high ? value >> 32 : ((uint32_t)value & (b->io ? ~3u : ~15u)) | b->flags;
}
static inline void pci_pt_bar_write(struct pci_pt_bar bars[6], unsigned i, uint32_t value) {
    if (i >= 6) return;
    bool high = bars[i].high;
    struct pci_pt_bar *b = &bars[high ? i-1 : i];
    if (!b->size) return;
    uint32_t mask = high ? UINT32_MAX : b->io ? ~3u : ~15u;
    bars[i].probe = (value & mask) == mask;
    if (bars[i].probe) return;
    if (high) b->guest = (b->guest & UINT32_MAX) | ((uint64_t)value << 32);
    else b->guest = (b->guest & UINT64_C(0xffffffff00000000)) | (value & mask);
    b->guest &= ~(b->size - 1);
}
struct pci_pt_msix_entry { uint32_t address_lo, address_hi, data, control; };
/* Only fixed, edge-triggered MSI to an 8-bit physical APIC destination. */
static inline bool pci_pt_message(uint32_t lo, uint32_t hi, uint32_t data) {
    return !hi && (lo & 0xfff00fffu) == 0xfee00000u &&
           !(data & ~0x40ffu) && (data & 255) >= 32 && (data & 255) != 255;
}
static inline bool pci_pt_range(uint64_t offset, uint64_t size, uint64_t start, uint64_t length) {
    return offset >= start && offset - start < length && size <= length - (offset - start);
}
#endif
