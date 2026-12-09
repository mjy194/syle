#ifndef SYLE_VM_DEVICES_PCI_PT_ACCESS_H
#define SYLE_VM_DEVICES_PCI_PT_ACCESS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif
struct fmm_memory;
struct fat_exit;
struct syle_pci_pt_failure { unsigned stage, cpu; const char *reason; uint64_t rip, gpa; uint8_t bytes[15]; size_t count; };
struct syle_pci_pt_access_io {
 void *ctx; uint64_t walk_phys_page_mask; bool allow_string_mmio;
 bool (*device_access)(void *, uint64_t, unsigned, bool, bool, uint64_t *);
 bool (*vmwrite)(void *, uint32_t, uint64_t);
 size_t (*io_fetch)(void *, uint64_t, uint8_t[15]);
};
void syle_pci_pt_failure_tail(const struct syle_pci_pt_failure *, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_mmio_failed(struct syle_pci_pt_failure *, unsigned, const struct fmm_memory *, const struct fat_exit *, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_cpu_mmio(struct syle_pci_pt_failure *, const struct fmm_memory *, const struct fat_exit *, uint64_t[15], unsigned, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_cpu_io(uint64_t[15], uint64_t, uint64_t, unsigned, const struct syle_pci_pt_access_io *);
bool syle_pci_pt_checked_access(uint64_t addr, unsigned width, bool io, bool write, uint64_t *value,
                                bool (*raw_access)(uint64_t, unsigned, bool, bool, uint64_t *));
struct syle_pci_pt_dump_state {
    uint64_t next_dump;
    unsigned dumps;
};
void syle_pci_pt_periodic_dump(struct syle_pci_pt_dump_state *, uint64_t reference, bool do_checkpoint,
                               void (*log_status)(void), bool (*checkpoint)(void));
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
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
}
#endif /* __cplusplus */

#endif
