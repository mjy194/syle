#ifndef SYLE_VTD_IOMMU_H
#define SYLE_VTD_IOMMU_H
#include <stdbool.h>
#include <stdint.h>
#include "firmware_memory.h"

struct vtd_bdf {
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
};

/* Enable Intel VT-d DMA remapping for a list of passthrough PCIe devices on
 * the same DRHD (bus 0 PCH devices), mapping only the guest's 4 GiB RAM
 * (mem->ram[]) while placing all other host PCIe devices (including Syle's
 * own xHCI USB boot controller) in VT-d Pass-Through mode. */
bool vtd_init_for_devices(uint64_t acpi_rsdp, const struct vtd_bdf *devs,
                          unsigned count, const struct firmware_memory *mem);
void vtd_disable(void);
bool vtd_active(void);
void vtd_log_status(void);
#endif
