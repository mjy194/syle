#ifndef SYLE_HV_PCI_PT_ACCESS_HPP
#define SYLE_HV_PCI_PT_ACCESS_HPP
#include "pci_pt_access.h"
namespace syle::pci_pt {
void pci_pt_failure_tail(const syle_pci_pt_failure &, const syle_pci_pt_access_io &) noexcept;
bool pci_pt_mmio_failed(syle_pci_pt_failure &, unsigned, const fmm_memory &, const fat_exit &, const syle_pci_pt_access_io &) noexcept;
bool pci_pt_cpu_mmio(syle_pci_pt_failure &, const fmm_memory &, const fat_exit &, uint64_t[15], unsigned, const syle_pci_pt_access_io &) noexcept;
bool pci_pt_cpu_io(uint64_t[15], uint64_t, uint64_t, unsigned, const syle_pci_pt_access_io &) noexcept;
bool pci_pt_checked_access(uint64_t addr, unsigned width, bool io, bool write, uint64_t *value,
                           bool (*raw_access)(uint64_t, unsigned, bool, bool, uint64_t *)) noexcept;
void pci_pt_periodic_dump(syle_pci_pt_dump_state &, uint64_t reference, bool do_checkpoint,
                          void (*log_status)(void), bool (*checkpoint)(void)) noexcept;
}
#endif
