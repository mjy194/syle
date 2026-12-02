#ifndef SYLE_PCI_DMA_SCOPE_H
#define SYLE_PCI_DMA_SCOPE_H
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t (*pci_dma_config_read)(uint8_t,uint8_t,uint8_t,uint8_t);
/* Resolve DMAR PCI paths through firmware-configured bridges.
 * Caller must validate scope[1] bytes are accessible within its ACPI record.
 * The reader exposes host segment-0 configuration; no writes are performed. */
static inline bool pci_scope_matches(pci_dma_config_read read, const uint8_t *scope, uint8_t bus, uint8_t dev, uint8_t fn) {
    unsigned len = scope[1];
    if (len < 8 || (len & 1u) || (scope[0] != 1 && scope[0] != 2)) return false;
    uint8_t current = scope[5];
    for (unsigned p = 6; p + 2 <= len; p += 2) {
        uint8_t d = scope[p], f = scope[p + 1];
        if (d >= 32 || f >= 8 || (read(current, d, f, 0) & 0xffffu) == 0xffffu) return false;
        if (p + 2 == len && scope[0] == 1) return current == bus && d == dev && f == fn;
        if (((read(current, d, f, 0x0c) >> 16) & 0x7fu) != 1) return false;
        uint32_t buses = read(current, d, f, 0x18);
        uint8_t secondary = buses >> 8, subordinate = buses >> 16;
        if (!secondary || secondary > subordinate || secondary == current) return false;
        if (p + 2 == len) return bus >= secondary && bus <= subordinate;
        current = secondary;
    }
    return false;
}

#endif
