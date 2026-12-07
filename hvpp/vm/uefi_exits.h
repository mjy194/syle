#ifndef SYLE_VM_UEFI_EXITS_H
#define SYLE_VM_UEFI_EXITS_H
#include "bsp_exits.h"
#include "runtime_abi.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "../../hv/firmware_dirty_transaction.h"
struct fmm_memory;
struct fat_exit;
struct firmware_memory;
enum syle_uefi_port {
    SYLE_UEFI_IMCR, SYLE_UEFI_PS2, SYLE_UEFI_ISA, SYLE_UEFI_PIT2,
    SYLE_UEFI_PT_PORT, SYLE_UEFI_PT_CFG, SYLE_UEFI_CONSOLE, SYLE_UEFI_CONSOLE_CFG,
    SYLE_UEFI_FWCFG, SYLE_UEFI_CMOS, SYLE_UEFI_PIC, SYLE_UEFI_PCI_PM,
};
struct syle_bus_bsp_piix;
struct syle_bus_pt_cfg;
struct firmware_smp_state;
struct firmware_vcpu_execution;
struct syle_console_io;
struct syle_uart_io;
struct ps2_controller_ops;
struct syle_pci_pt_access_io;
struct syle_uefi_pio {
    struct vm_device_state *devices;
    struct firmware_memory *memory;
    struct firmware_smp_state *smp_state;
    struct firmware_vcpu_execution *bsp;
    const struct syle_console_io *console_io;
    const struct syle_uart_io *uart;
    bool (*legacy_write)(void *,uint32_t,uint64_t);
    const struct ps2_controller_ops *ps2_ops;
    bool ps2_observe;
    const struct syle_pci_pt_access_io *pt_io;
    bool fwcfg_info, rtc_calendar;
    bool (*irq_identity)(void);
    struct syle_vm_handle vm;
    const struct syle_bus_bsp_piix *piix;
    const struct syle_bus_pt_cfg *pt_cfg;
    bool (*read)(uint32_t,uint64_t *);
    uint64_t *gpr;
    uint8_t *elcr;
    uint32_t pci_address;
    bool disk, console, smp, ps2, pic_active, irq_ready, irq_masked;
    bool (*retiring)(uint64_t,uint64_t,uint64_t,bool *);
    bool (*pt_port)(uint64_t,bool);
    bool (*write)(uint32_t,uint64_t);
    void *imcr_ctx;
    bool (*imcr_io)(void *,uint64_t *,uint64_t,uint64_t,unsigned);
    bool (*handle)(enum syle_uefi_port,const struct firmware_exit_frame *,unsigned);
    void (*trace)(const char *);
};
bool syle_uefi_pio_exit(const struct firmware_exit_frame *, const struct syle_uefi_pio *);
bool syle_uefi_cmos(const struct syle_uefi_pio *, uint64_t gpr[15], const struct firmware_exit_frame *, bool bsp);
bool syle_uefi_fwcfg(const struct syle_uefi_pio *, const struct firmware_exit_frame *);
struct syle_bus_ap_mmio;
struct syle_uefi_mmio {
    const struct syle_bus_ap_mmio *devices;
    struct firmware_memory *memory;
    uint64_t caps;
    bool legacy_pic_quiet;
    bool *handoff;
    uint64_t *gpr;
    bool (*read)(uint32_t,uint64_t *);
    bool (*cpu_query)(uint32_t *,uint32_t *);
    bool (*irq_handoff)(void);
    bool (*irq)(const struct fmm_memory *,const struct fat_exit *,uint64_t,uint64_t *);
    bool (*icr)(const struct fmm_memory *,const struct fat_exit *);
    bool (*lapic)(const struct fmm_memory *,const struct fat_exit *);
    const struct syle_uefi_legacy_mmio *legacy;
    void (*trace)(const char *);
    void (*number)(uint64_t);
};
bool syle_uefi_mmio_exit(const struct firmware_exit_frame *, const struct syle_uefi_mmio *);
struct firmware_vcpu_execution;
struct firmware_rom_observation;
struct lpic_state;
struct fwl_region;
struct syle_uefi_legacy_mmio {
    struct firmware_vcpu_execution *cpu;
    struct firmware_rom_observation *rom;
    const struct lpic_state *pic;
    uint64_t caps;
    bool halt_observation;
    bool (*clock_sync)(void);
    const struct fwl_region *code_region, *vars_region;
    void (*instruction_diag)(uint64_t);
    void (*id_diag)(const struct fmm_memory *,const struct fat_exit *);
    void (*lvt_diag)(const struct fmm_memory *,const struct fat_exit *);
    bool (*commit_failed)(void);
    bool (*dirty_admit)(void);
    bool (*sample)(void *);
    enum fwd_cas_result (*dirty_cas)(void *,uint64_t *,uint64_t,uint64_t);
    enum fwd_cas_result (*accessed_cas)(void *,uint64_t *,uint64_t,uint64_t);
    bool (*pic_write)(void *,uint32_t,uint64_t);
    bool (*irq_write)(void *,uint32_t,uint64_t);
    bool (*irq_identity)(void);
    bool (*observation_ok)(void);
    void (*trace)(const char *);
    void (*number)(uint64_t);
};
bool syle_uefi_legacy_mmio(const struct fmm_memory *,const struct fat_exit *,uint32_t,uint32_t,
                            const struct syle_uefi_legacy_mmio *);
#ifdef __cplusplus
}
#endif
#endif
