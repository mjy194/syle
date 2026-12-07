#ifndef SYLE_VM_DEVICES_EXIT_CONTEXT_H
#define SYLE_VM_DEVICES_EXIT_CONTEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../bus_legacy.h"
#include "../uefi_exits.h"
#include "pio_router.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Per-VM static device exit wiring initialized once during runtime assembly.
 * Contains zero compile-time guest OS macros; all capabilities and routes are data. */
struct syle_dev_exit_static {
    struct vm_device_state *devices;
    struct firmware_memory *memory;
    struct firmware_smp_state *smp_state;
    struct firmware_vcpu_execution *bsp;
    uint8_t *elcr;

    const struct syle_console_io *console_io;
    const struct syle_uart_io *uart;
    const struct ps2_controller_ops *ps2_ops;
    const struct syle_pci_pt_access_io *pt_io;
    const struct syle_bus_pt_cfg *pt_cfg_template;
    const struct syle_uefi_legacy_mmio *legacy_mmio;

    struct syle_pci_pt_failure *pt_failure;
    bool (*pt_address)(uint64_t, bool);
    bool (*ap_pt_port)(void *, unsigned);

    bool (*legacy_write)(void *, uint32_t, uint64_t);
    bool (*pic_write)(void *, uint32_t, uint64_t);
    bool (*read)(uint32_t, uint64_t *);
    bool (*traced_rd)(uint32_t, uint64_t *);
    bool (*write)(uint32_t, uint64_t);
    bool (*irq_identity)(void);

    bool (*retiring)(uint64_t, uint64_t, uint64_t, bool *);
    bool (*bsp_handle)(enum syle_uefi_port, const struct firmware_exit_frame *, unsigned);

    size_t (*ap_fetch)(void *, uint64_t, uint8_t *);
    bool (*ap_scalar)(void *, uint64_t, uint64_t, const uint8_t *, size_t);
    bool (*ap_disk_port)(void *, unsigned);
    bool (*ap_device)(void *, enum vm_pio_device, const struct vm_pio_request *);
    syle_legacy_irq_line irq_line;

    bool (*decode_mov)(const struct fmm_memory *, const struct fat_exit *, const uint64_t *,
                       struct guest_mmio_mov *, uint64_t, unsigned);
    bool (*cpu_query)(uint32_t *, uint32_t *);
    bool (*irq_handoff)(void);
    bool (*irq_mmio)(const struct fmm_memory *, const struct fat_exit *, uint64_t, uint64_t *);
    bool (*icr_mmio)(const struct fmm_memory *, const struct fat_exit *);
    bool (*lapic_mmio)(const struct fmm_memory *, const struct fat_exit *);

    void (*trace)(const char *);
    void (*number)(uint64_t);

    uint64_t ept_caps;
    bool smp;
    bool ps2;
    bool disk;
    bool console;
    bool passthrough;
    bool reset;
    bool pit2;
    bool rtc;
    bool tick_legacy;
    bool fwcfg_info;
    bool has_hpet_clock;
};

/* Per-exit dynamic snapshot supplied on each BSP/AP PIO or MMIO exit. */
struct syle_dev_exit_dynamic {
    struct syle_vm_handle vm;
    uint64_t *gpr;
    const struct syle_bus_bsp_piix *piix;
    const struct syle_hpet_clock_io *clock;
    bool *handoff;
    uint32_t pci_address;
    bool ps2_observe;
    bool rtc_calendar;
    bool pic_active;
    bool irq_ready;
    bool irq_masked;
    bool legacy_pic_quiet;
    bool ioapic_active;
};

struct syle_dev_exit_context {
    struct syle_dev_exit_static cfg;
    bool initialized;
};

/* Transactional init: rejects null/already-initialized context without mutating existing state. */
bool syle_dev_exit_context_init(struct syle_dev_exit_context *ctx, const struct syle_dev_exit_static *cfg);
void syle_dev_exit_context_reset(struct syle_dev_exit_context *ctx);

bool syle_dev_exit_bsp_pio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                           const struct syle_dev_exit_dynamic *dyn);
bool syle_dev_exit_ap_pio(const struct syle_dev_exit_context *ctx, const struct cpu_instruction *i,
                          const struct cpu_instruction_io *io, const struct syle_dev_exit_dynamic *dyn);
bool syle_dev_exit_bsp_mmio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                            const struct syle_dev_exit_dynamic *dyn);
struct syle_bus_ap_mmio syle_dev_exit_ap_mmio_view(const struct syle_dev_exit_context *ctx,
                                                   const struct syle_dev_exit_dynamic *dyn);

#ifdef __cplusplus
}
#endif

#endif /* SYLE_VM_DEVICES_EXIT_CONTEXT_H */
