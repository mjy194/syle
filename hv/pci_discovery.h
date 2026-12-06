#ifndef SYLE_PCI_DISCOVERY_H
#define SYLE_PCI_DISCOVERY_H
#include <stdint.h>
#include "../include/syle/pci_inventory.h"
/* Segment 0 conventional configuration space. Enumeration is read-only and
 * includes firmware-configured secondary buses and multifunction devices. */
typedef uint32_t (*pci_discovery_read)(uint8_t, uint8_t, uint8_t, uint8_t);
typedef void (*pci_discovery_visit)(uint8_t, uint8_t, uint8_t, void *);
static inline void pci_discover(pci_discovery_read read, pci_discovery_visit visit, void *ctx) {
    for (unsigned b = 0; b < 256; b++)
        for (unsigned d = 0; d < 32; d++) {
            if ((read(b, d, 0, 0) & 0xffffu) == 0xffffu) continue;
            unsigned functions = (read(b, d, 0, 0x0c) & 0x800000u) ? 8 : 1;
            for (unsigned f = 0; f < functions; f++)
                if ((read(b, d, f, 0) & 0xffffu) != 0xffffu) visit(b, d, f, ctx);
        }
}
static inline struct syle_pci_device pci_describe(pci_discovery_read read,
                                                 uint8_t b, uint8_t d, uint8_t f) {
#ifdef __cplusplus
    struct syle_pci_device v{};
#else
    struct syle_pci_device v = {0};
#endif
    v.bdf = ((unsigned)b << 8) | (d << 3) | f;
    v.id = read(b, d, f, 0);
    v.class_revision = read(b, d, f, 8);
    v.header_type = (uint8_t)(read(b, d, f, 0x0c) >> 16);
    unsigned type = v.header_type & 0x7f;
    unsigned bars = type == 0 ? 6 : type == 1 ? 2 : 0;
    for (unsigned i = 0; i < bars; i++) v.bars[i] = read(b, d, f, 0x10 + 4 * i);
    if (type == 1) v.bridge_buses = read(b, d, f, 0x18);
    if (type <= 1 && (read(b, d, f, 4) & (1u << 20))) {
        uint8_t p = (uint8_t)read(b, d, f, 0x34);
        uint64_t seen = 0;
        while (p) {
            if (p < 0x40 || (p & 3) || (seen & (UINT64_C(1) << (p / 4)))) {
                v.flags |= SYLE_PCI_BAD_CAPS;
                break;
            }
            seen |= UINT64_C(1) << (p / 4);
            uint32_t cap = read(b, d, f, p);
            if ((cap & 255) == 5) v.msi = p;
            if ((cap & 255) == 0x11) v.msix = p;
            if ((cap & 255) == 0x10) v.pcie = p;
            p = (uint8_t)(cap >> 8);
        }
    }
    return v;
}
struct pci_inventory_scan { pci_discovery_read read; struct syle_pci_inventory *out; };
static inline void pci_inventory_visit(uint8_t b, uint8_t d, uint8_t f, void *opaque) {
    struct pci_inventory_scan *scan = (struct pci_inventory_scan *)opaque;
    struct syle_pci_inventory *out = scan->out;
    out->total++;
    if (out->count == SYLE_PCI_MAX_DEVICES) { out->flags |= SYLE_PCI_TRUNCATED; return; }
    out->devices[out->count++] = pci_describe(scan->read, b, d, f);
}
static inline void pci_inventory_build(pci_discovery_read read, struct syle_pci_inventory *out) {
    struct pci_inventory_scan scan = {read, out};
    out->abi = SYLE_PCI_ABI; out->count = out->total = out->flags = 0;
    pci_discover(read, pci_inventory_visit, &scan);
    for (unsigned i = 0; i < out->count; i++) {
        struct syle_pci_device *v = &out->devices[i];
        unsigned bus = v->bdf >> 8;
        if (!bus) continue;
        for (unsigned j = 0; j < out->count; j++) {
            const struct syle_pci_device *bridge = &out->devices[j];
            unsigned secondary = (bridge->bridge_buses >> 8) & 255;
            unsigned subordinate = (bridge->bridge_buses >> 16) & 255;
            unsigned primary = bridge->bridge_buses & 255;
            if ((bridge->header_type & 0x7f) != 1 || primary != (bridge->bdf >> 8) ||
                (!secondary || secondary == primary) || secondary > subordinate || secondary != bus) continue;
            if (v->flags & SYLE_PCI_PARENT_VALID) {
                v->flags |= SYLE_PCI_AMBIGUOUS_PARENT;
            } else {
                v->parent_bdf = bridge->bdf;
                v->flags |= SYLE_PCI_PARENT_VALID;
            }
        }
        if (v->flags & SYLE_PCI_AMBIGUOUS_PARENT) v->flags &= ~SYLE_PCI_PARENT_VALID;
    }
}
#endif
