#ifndef SYLE_HV_PCI_PT_ACCESS_H
#define SYLE_HV_PCI_PT_ACCESS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct fmm_memory;
struct fat_exit;
struct syle_pci_pt_failure { unsigned stage, cpu; const char *reason; uint64_t rip, gpa; uint8_t bytes[15]; size_t count; };
struct syle_pci_pt_access_io {
 void *ctx; uint64_t walk_phys_page_mask; bool allow_string_mmio;
 bool (*validate_mmio)(void *, const struct fmm_memory *, uint64_t, unsigned, bool, const struct fat_exit *, uint64_t);
 bool (*prepare_ram_operand)(void *, const struct fmm_memory *, uint64_t, unsigned, bool, uint8_t **);
 bool (*device_access)(void *, uint64_t, unsigned, bool, bool, uint64_t *);
 bool (*vmwrite)(void *, uint32_t, uint64_t);
 size_t (*io_fetch)(void *, uint64_t, uint8_t[15]);
 void (*log_text)(void *, const char *);
 void (*log_hex)(void *, uint64_t);
 void (*on_mmio_fail)(void *);
};
void syle_pci_pt_failure_tail(const struct syle_pci_pt_failure *, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_mmio_failed(struct syle_pci_pt_failure *, unsigned, const struct fmm_memory *, const struct fat_exit *, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_cpu_mmio(struct syle_pci_pt_failure *, const struct fmm_memory *, const struct fat_exit *, uint64_t[15], unsigned, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_cpu_io(uint64_t[15], uint64_t, uint64_t, unsigned, const struct syle_pci_pt_access_io *);
#ifdef __cplusplus
}
#endif
#endif
