#include "../../hv/pci_discovery.h"
#include "../pci_dma_scope.h"
#include <assert.h>
#include <stdio.h>
struct device { unsigned bus, dev, fn; uint32_t header, buses; };
static const struct device devices[] = {
    {0, 1, 0, 0x10000, 0x050200}, /* bridge to buses 2..5 */
    {2, 3, 0, 0x10000, 0x050502}, /* bridge to bus 5 */
    {5, 7, 0, 0x800000, 0}, {5, 7, 6, 0, 0},
    {255, 31, 0, 0, 0}
};
static unsigned cap_loop, duplicate_bridge;
static uint32_t read_config(uint8_t b, uint8_t d, uint8_t f, uint8_t r) {
    if (duplicate_bridge && b == 0 && d == 2 && f == 0)
        return r == 0 ? 0x12348086 : r == 0x0c ? 0x10000 : r == 0x18 ? 0x050200 : 0;
    if (b == 5 && d == 7 && f == 0) {
        if (r == 4) return 1u << 20;
        if (r == 0x34) return 0x40;
        if (r == 0x40) return 0x4405;
        if (r == 0x44) return 0x4811;
        if (r == 0x48) return cap_loop ? 0x4010 : 0x10;
        if (r == 0x10) return 0x12345004;
        if (r == 0x14) return 0x48;
    }
    for (unsigned i = 0; i < sizeof(devices)/sizeof(devices[0]); i++) {
        const struct device *v = &devices[i];
        if (v->bus == b && v->dev == d && v->fn == f)
            return r == 0 ? 0x12348086 : r == 0x0c ? v->header : r == 0x18 ? v->buses : 0;
    }
    return 0xffffffff;
}
static void visit(uint8_t b, uint8_t d, uint8_t f, void *ctx) {
    unsigned *n = ctx;
    assert(*n < sizeof(devices)/sizeof(devices[0]));
    assert(devices[*n].bus == b && devices[*n].dev == d && devices[*n].fn == f);
    ++*n;
}
static uint32_t crowded(uint8_t b, uint8_t d, uint8_t f, uint8_t r) {
    (void)d;
    if (b >= 5 || f) return 0xffffffff;
    return r == 0 ? 0x12348086 : 0;
}
int main(void) {
    unsigned count = 0;
    pci_discover(read_config, visit, &count);
    assert(count == 5);
    uint8_t endpoint[] = {1, 12, 0, 0, 0, 0, 1, 0, 3, 0, 7, 6};
    assert(pci_scope_matches(read_config, endpoint, 5, 7, 6));
    assert(!pci_scope_matches(read_config, endpoint, 5, 7, 0));
    uint8_t bridge[] = {2, 8, 0, 0, 0, 0, 1, 0};
    assert(pci_scope_matches(read_config, bridge, 5, 7, 6));
    assert(!pci_scope_matches(read_config, bridge, 6, 7, 6));
    bridge[1] = 7;
    assert(!pci_scope_matches(read_config, bridge, 5, 7, 6));
    endpoint[8] = 31;
    assert(!pci_scope_matches(read_config, endpoint, 5, 7, 6));
    struct syle_pci_inventory inventory;
    pci_inventory_build(read_config, &inventory);
    assert(inventory.count == 5 && inventory.total == 5 && !inventory.flags);
    assert(inventory.devices[1].parent_bdf == 8);
    assert(inventory.devices[1].flags & SYLE_PCI_PARENT_VALID);
    assert(inventory.devices[2].parent_bdf == 0x218);
    assert(inventory.devices[2].msi == 0x40 && inventory.devices[2].msix == 0x44);
    assert(inventory.devices[2].pcie == 0x48);
    assert(inventory.devices[2].bars[0] == 0x12345004 && inventory.devices[2].bars[1] == 0x48);
    assert(!(inventory.devices[4].flags & SYLE_PCI_PARENT_VALID));
    cap_loop = 1;
    pci_inventory_build(read_config, &inventory);
    assert(inventory.devices[2].flags & SYLE_PCI_BAD_CAPS);
    cap_loop = 0; duplicate_bridge = 1;
    pci_inventory_build(read_config, &inventory);
    assert(inventory.count == 6);
    assert(inventory.devices[2].flags & SYLE_PCI_AMBIGUOUS_PARENT);
    assert(!(inventory.devices[2].flags & SYLE_PCI_PARENT_VALID));
    pci_inventory_build(crowded, &inventory);
    assert(inventory.count == SYLE_PCI_MAX_DEVICES && inventory.total == 160);
    assert(inventory.flags & SYLE_PCI_TRUNCATED);
    assert(sizeof(struct syle_pci_device) == 48);
    puts("PCI discovery: topology, capabilities, malformed chains, truncation and DMA scopes PASS");
}
