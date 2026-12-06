#ifndef SYLE_PCI_PASSTHROUGH_H
#define SYLE_PCI_PASSTHROUGH_H
#include <stdbool.h>
#include <stdint.h>
#include "firmware_memory.h"
#ifdef __cplusplus
extern "C" {
#endif


/* OS-independent discovery and default guest assignment. Host-owned and
 * unsupported functions remain on host with a PCI_PT.POLICY reason. */
bool pci_pt_init(uint64_t acpi_rsdp, struct firmware_memory *mem, uint32_t host_bsp_apic_id);
bool pci_pt_active(void);
/* Query on the same serialized lifecycle path as pci_pt_active. */
bool pci_pt_has_nvme(void);
bool pci_pt_config(unsigned guest_dev, uint64_t *rax, unsigned off, unsigned width, bool write,
                   struct firmware_memory *mem, bool *need_invept);
/* MMIO and port I/O belonging to currently decoded guest BARs. The caller
 * validates the fault/instruction before performing access. */
bool pci_pt_address(uint64_t address,bool io);
bool pci_pt_access(uint64_t address,unsigned width,bool io,bool write,uint64_t *value);
bool pci_pt_take_irq(uint8_t *guest_vec, uint8_t *guest_dest);
void pci_pt_log_status(void);
bool pci_pt_quiesce_restart(void);
/* False retains ownership; caller must retain Guest memory and retry. */
bool pci_pt_shutdown(void);
#ifdef __cplusplus
}
#endif
#endif
