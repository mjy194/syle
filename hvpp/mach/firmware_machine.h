#ifndef SYLE_MACH_FIRMWARE_MACHINE_H
#define SYLE_MACH_FIRMWARE_MACHINE_H

#include "firmware_memory_owner.h"
#include "../../hv/uefi_platform_abi.h"
#include "../vm/vmem/execution_sync.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct firmware_vcpu_execution;
struct lvh_context;
struct lvh_ops;
struct lvb_context;
struct sg_memory_ops;
struct vmx_memory_snapshot;
struct vmx_nested_engine;
struct syle_nested_ops;
struct ffc_state;
struct vro_io;
struct host_context;
struct syle_uefi_control_io;

struct syle_machine_host {
    struct lvh_context *bsp;
    const struct lvh_ops *bsp_ops;
    struct lvb_context *bsp_backend;
    unsigned lanes, cpus;
    size_t memory_layout_size, disk_layout_size;
    uint64_t rsp, rip;
    bool resources_ready;
    bool (*safe)(void);
    bool (*switch_vmcs)(uint64_t, uint64_t);
    bool (*read)(uint32_t, uint64_t *);
    bool (*current_vmcs)(uint64_t *);
    const struct lvh_context *(*ap_host)(unsigned id);
    bool (*quiescent)(void);
    void (*fatal)(void);
    void (*log)(const char *);
    void (*number)(uint64_t);
};

/* Hardware/allocator bindings borrow the existing native controller and banks. */
struct syle_machine_assembly {
    struct syle_machine_host host;
    struct lhcr_source *clock;
    const struct sg_memory_ops *memory_ops;
    const uint8_t *rom, *vars, *seed;
    size_t rom_size, vars_size, seed_size;
    bool retain, *halt_supported;
    bool (*cpu_init)(void);
    bool (*clock_init)(struct firmware_vm *);
    bool (*bind_arch)(struct firmware_vcpu_execution *, uint64_t *);
    bool open_lanes;
    bool (*nested_bind)(struct vmx_nested_engine *, struct syle_nested_ops *);
    bool (*legacy_init)(struct firmware_vm *);
    bool (*disk_init)(struct firmware_vm *, struct vro_io, const uint8_t *, size_t);
    bool (*pt_init)(struct firmware_vm *);
    bool (*has_nvme)(void);
    void (*mark_early)(const char *);
    uint64_t *observed;
};

struct syle_machine_sync {
    struct firmware_vm *vm;
    unsigned host_aps, guest_aps;
    uint64_t armed_rip;
    bool (*controller)(void *);
    bool (*host_ap_ready)(void *, unsigned);
};

struct syle_machine_reserve {
    struct syle_machine_host host;
    struct syle_machine_sync sync;
    unsigned host_vcpus, vcpu_default, vcpu_capacity, nested_capacity;
    size_t memory_layout_size, disk_layout_size;
    const bool *resources_ready;
    bool retain;
    bool (*pt_active)(void);
    bool (*dma_active)(void);
    bool (*quiesce_dma)(void);
    void (*fresh)(struct firmware_vm *);
    void (*display_reset)(void);
};
bool syle_machine_reserve_runtime(struct firmware_vm *, uint64_t, bool *, uint64_t *, const struct syle_machine_reserve *);

bool syle_machine_prepare_runtime(struct firmware_vm *, const struct syle_machine_assembly *);
bool syle_machine_snapshot(const struct syle_machine_host *, struct firmware_vm *, uint64_t *);
void syle_machine_fresh_domain(struct firmware_vm *, bool retain);
bool syle_machine_memory_invalidate(const struct syle_machine_sync *, void *, const struct firmware_memory *, uint64_t);

struct syle_machine_control {
    struct firmware_vm *vm;
    struct syle_uefi_control_io *io;
    bool (*enter)(struct host_context *);
    void (*leave)(struct host_context *);
    bool (*clean)(const struct firmware_vm *);
    void (*fatal)(void);
    bool *warm;
    const struct syle_firmware_release_io *release;
    bool (*detach_execution)(struct firmware_vm *);
    void (*released)(struct firmware_vm *, uint64_t reads, uint64_t writes, uint64_t flushes);
};

int syle_machine_create(const struct syle_machine_control *, uint64_t profile);
int syle_machine_start(const struct syle_machine_control *, struct syle_firmware_start_state *, const struct syle_firmware_start_io *);
int syle_machine_stop(const struct syle_machine_control *);
int syle_machine_release(const struct syle_machine_control *);
int syle_machine_power_menu_key(const struct syle_machine_control *, uint8_t (*ps2_in)(uint16_t), bool *mouse_down);

struct syle_machine_detach_ops {
    void *ctx;
    unsigned vcpu_count;
    void (*report_smp_clock)(void *ctx);
    void (*report_l1_latency)(void *ctx);
    void (*drop_nested)(void *ctx);
    bool (*release_aps_host)(void *ctx);
    bool (*release_ap_tpr)(void *ctx, unsigned id);
    bool (*close_ap_cpu)(void *ctx, unsigned id);
    void (*reset_smp_state)(void *ctx);
    bool (*stop_fast_reference)(void *ctx);
    bool (*release_bsp_vmcs)(void *ctx);
    bool (*close_bsp_cpu)(void *ctx);
    bool (*release_msr_lists)(void *ctx);
    bool (*release_bsp_tpr)(void *ctx);
    void (*revoke_graphics)(void *ctx);
};
bool syle_machine_detach_execution(const struct syle_machine_detach_ops *ops);

struct syle_machine_poweroff_ops {
    void *ctx;
    bool persistent_storage;
    void (*output_mode)(unsigned mode);
    void (*log)(const char *text);
    void (*log_pci_pt_status)(void);
    bool (*flush_backing)(void *ctx);
    bool (*quiesce_restart)(void);
    void (*log_checkpoint)(void);
    bool (*pci_pt_shutdown)(void);
    bool (*is_kvm_env)(void);
    void (*reboot_cf9)(void);
};
bool syle_machine_platform_poweroff(const struct syle_machine_poweroff_ops *ops);

#ifdef __cplusplus
}
#endif
#endif
