#ifndef SYLE_PCI_INVENTORY_H
#define SYLE_PCI_INVENTORY_H
/* Fixed-width ABI, independent of libc and kernel headers. BARs are raw
 * configuration values, not sizes. Discovery never writes all-ones to BARs. */
#define SYLE_PCI_ABI 1u
#define SYLE_PCI_MAX_DEVICES 128u
#define SYLE_PCI_PARENT_VALID 1u
#define SYLE_PCI_BAD_CAPS 2u
#define SYLE_PCI_AMBIGUOUS_PARENT 4u
#define SYLE_PCI_TRUNCATED 1u
struct syle_pci_device {
    unsigned short segment, bdf, parent_bdf, flags;
    unsigned int id, class_revision, bridge_buses;
    unsigned char header_type, msi, msix, pcie;
    unsigned int bars[6];
};
struct syle_pci_inventory {
    unsigned int abi, count, total, flags;
    struct syle_pci_device devices[SYLE_PCI_MAX_DEVICES];
};
#endif
