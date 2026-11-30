#ifndef SYLE_PCI_PASSTHROUGH_H
#define SYLE_PCI_PASSTHROUGH_H
#include <stdbool.h>
#include <stdint.h>
#include "firmware_memory.h"

/* Multi-device host PCIe passthrough under Intel VT-d DMA remapping:
 *   Guest 00:04.0 -> Host 00:14.0 (Intel PCH USB 3.2 xHCI)
 *   Guest 00:05.0 -> Host 00:1f.6 (Intel I219-LM Ethernet)
 *   Guest 00:06.0 -> Host 00:14.3 (Intel CNVi Wi-Fi 6E AX211)
 */
bool pci_pt_init(uint64_t acpi_rsdp, struct firmware_memory *mem, uint32_t host_bsp_apic_id);
bool pci_pt_active(void);
bool pci_pt_config(unsigned guest_dev, uint64_t *rax, unsigned off, unsigned width, bool write,
                   struct firmware_memory *mem, bool *need_invept);
bool pci_pt_take_irq(uint8_t *guest_vec, uint8_t *guest_dest);
void pci_pt_log_status(void);
bool pci_pt_quiesce_restart(void);
void pci_pt_shutdown(void);
#endif
