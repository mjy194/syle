#ifndef SYLE_PCI_MMIO_WINDOW_H
#define SYLE_PCI_MMIO_WINDOW_H
#include <stdint.h>
#include <stdbool.h>
/* Keep in sync with the PCI0 QWordMemory resource in m2/windows/pci.asl.
 * This aperture lies above guest RAM and fits the advertised 36-bit GPA. */
#define PCI_MMIO64_BASE UINT64_C(0x800000000)
#define PCI_MMIO64_END UINT64_C(0x1000000000)
static inline bool pci_mmio64_range(uint64_t base,uint64_t size) {
    return size && base>=PCI_MMIO64_BASE && base<PCI_MMIO64_END &&
           size<=PCI_MMIO64_END-base;
}
#endif
