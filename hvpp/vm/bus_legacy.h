#ifndef SYLE_VM_BUS_LEGACY_H
#define SYLE_VM_BUS_LEGACY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct fmm_memory;
struct fat_exit;
struct vm_device_state;
struct syle_legacy_clock;
struct routed_ioapic_state;
struct ioapic;
typedef bool (*syle_bus_irq_line)(struct ioapic *, unsigned, bool);
typedef bool (*syle_bus_ioapic_reg)(struct routed_ioapic_state *, unsigned, bool, uint32_t *);
struct guest_apic;

struct syle_pci_pt_failure;
struct syle_pci_pt_access_io;
struct syle_hpet_clock_io;
struct guest_mmio_mov;
struct syle_bus_ap_mmio {
    struct syle_pci_pt_failure *pt_failure;
    const struct syle_pci_pt_access_io *pt_io;
    struct vm_device_state *devices;
    const struct syle_hpet_clock_io *clock;
    struct syle_vm_handle vm;
    bool (*decode_mov)(const struct fmm_memory *, const struct fat_exit *, const uint64_t *,
                       struct guest_mmio_mov *, uint64_t, unsigned);
    bool (*write)(void *, uint32_t, uint64_t);
    bool (*pt_address)(uint64_t, bool);
    bool (*ioapic)(const struct fmm_memory *, const struct fat_exit *, uint64_t, uint64_t *);
};
int syle_bus_ap_mmio(const struct syle_bus_ap_mmio *, const struct fmm_memory *, const struct fat_exit *, uint64_t *,
                     unsigned);
bool syle_bus_hpet_mmio(const struct syle_bus_ap_mmio *, const struct fmm_memory *, const struct fat_exit *, uint64_t *);

bool syle_bus_ioapic(struct routed_ioapic_state *, syle_bus_ioapic_reg, unsigned, unsigned, bool, uint32_t *);
bool syle_bus_tick_legacy(struct vm_device_state *, const struct syle_legacy_clock *);
bool syle_bus_tick_hpet(struct vm_device_state *, uint64_t, syle_bus_irq_line);
bool syle_bus_poll_lines(struct vm_device_state *, syle_bus_irq_line);

struct firmware_memory;
struct syle_bus_pt_cfg {
    struct firmware_memory *mem;
    uint32_t address;
    size_t (*fetch)(uint64_t, uint8_t *);
    bool (*config)(unsigned, uint64_t *, unsigned, unsigned, bool, struct firmware_memory *, bool *);
    bool (*synchronize)(struct firmware_memory *);
    bool (*commit)(void *, uint32_t, uint64_t);
};
bool syle_bus_pt_cfg_exit(const struct syle_bus_pt_cfg *, unsigned dev, uint64_t gpr[15], uint64_t rip,
                          uint64_t qual, unsigned len);

/* Transfer an already decoded HPET operation through the bus, maintaining
 * the caller's existing native/nested retirement transaction. */

struct syle_hpet_clock_io;
bool syle_bus_hpet_timed(struct vm_device_state *, const struct syle_hpet_clock_io *, unsigned off, unsigned w,
                        bool wr, uint64_t value, void *, bool (*commit)(void *, uint64_t));

struct fpp_state;
struct firmware_exit_frame;
struct syle_bus_bsp_piix {
    struct fpp_state *state;
    uint64_t *gpr;
    const uint64_t *epoch, *reference;
    bool quiet;
    bool (*sync)(void);
    bool (*read)(uint32_t, uint64_t *);
    size_t (*fetch)(uint64_t, uint8_t *);
    bool (*commit)(void *, uint32_t, uint64_t);
    void (*trace)(const char *);
    void (*number)(uint64_t);
    void (*diagnose)(uint64_t);
};
bool syle_bus_bsp_piix_exit(const struct syle_bus_bsp_piix *, const struct firmware_exit_frame *, unsigned port);

bool syle_bus_piix_exit(struct fpp_state *, uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t q,
                        unsigned len, uint64_t epoch, uint64_t ref, const uint8_t *bytes, unsigned n,
                        bool (*commit)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
}
#endif

#endif
