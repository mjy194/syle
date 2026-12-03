#ifndef SYLE_FIRMWARE_VM_H
#define SYLE_FIRMWARE_VM_H
#include "../firmware_memory.h"
#include "../firmware_piix_pm.h"
#include "../firmware_platform_id.h"
#include "../firmware_cmos_access.h"
#include "../devices/pci_serial.h"
#include "../firmware_fwcfg_transaction.h"
#include "../../hvpp/vm/devices/pic/masked.h"
#include "../platform/legacy_isa.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
#include "../linux_port80.h"
#include "firmware_control.h"
#include "../platform/control.h"
#include "firmware_vcpu.h"
#include "firmware_ap.h"
#include "firmware_capacity.h"
#include "firmware_smp.h"
#include "firmware_interrupts.h"
#include "firmware_rom.h"
#include "../../hvpp/vm/devices/hpet.h"
#include "../devices/ps2.h"
#include "../../hvpp/vm/devices/ioapic_state.h"
#include "../../include/syle/host_block.h"
#include "../devices/virtio_blk/firmware_ram_adapter.h"
#include "../devices/virtio_blk/work.h"
#include "../devices/virtio_blk/access.h"
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../devices/virtio_blk/rw_transport.h"
#endif
#include "../firmware_tsc_read.h"
#ifdef SYLE_M2_NESTED
#include "firmware_nested.h"
#endif

/* These devices are shared by every vCPU in one firmware VM. The owner must
 * serialize device accesses; RTC operations share one reentry/failure guard.
 * Keep memory ownership separate from per-vCPU execution and host CPU state.
 * Existing device prepare/release operations control the members' lifetimes;
 * never clear this object while memory or device DMA remains owned. */
#ifdef SYLE_FIRMWARE_PERSISTENT
typedef struct vrwt firmware_disk_device;
#else
typedef struct vrt firmware_disk_device;
#endif
struct firmware_vm_devices {
    /* The adapter borrows VM RAM and must be aborted before RAM teardown. */
    firmware_disk_device disk;
    struct firmware_block_access disk_access;
    struct vfr disk_ram;
    /* Binding and selected driver survive together until close succeeds.
     * Warm restart deliberately retains this binding under the old policy. */
    struct host_block_binding backing;
    struct firmware_block_work block_work;
    struct hpet_device hpet;
    struct hpet_delivery hpet_delivery;
    struct hpet_access_guard hpet_access;
    struct fpp_state pci;
    struct fpid_state identity;
    struct fcr_state rtc;
    struct fcr_access_guard rtc_access;
    struct fwc_state firmware_config;
    struct lpic_state pic;
    /* Firmware PCI polling UART; distinct from the legacy ISA UART domain. */
    struct fcon_state console;
    /* UART callbacks point into this domain: keep its address stable. */
    struct lpd_domain legacy;
    bool legacy_ready;
    struct lpit2 pit2;
    bool pit2_ready;
    struct lp80_state post;
    struct ps2_controller_state ps2;
    struct routed_ioapic_state ioapic;
};
struct firmware_vm {
    /* Stable while native callbacks/VMCS references are bound. */
    struct firmware_vcpu_execution bsp;
#ifdef SYLE_M2_DUAL_VCPU
    struct firmware_ap_cpu aps[FW_CPU_CAPACITY-1];
#endif
#ifdef SYLE_M2_NESTED
    /* One L1 context per supported nested vCPU; array identity is stable. */
    struct nested_l1_context nested[NESTED_L1_CPUS];
    struct nested_l1_context *nested_current;
    bool nested_enabled;
#endif
    /* Shared time origin used by BSP, AP and nested execution. This legacy
     * adapter also retains BSP sampling/adjustment receipts; AP adjustments
     * remain per-AP. Do not reset while any vCPU can still execute. */
    struct ftsc_state tsc;
    struct firmware_smp_state smp;
    struct firmware_interrupt_runtime interrupts;
    struct firmware_rom_observation rom;
    struct syle_vm_handle *vm_handle;
    unsigned vcpu_count, selected_ap;
    bool bsp_halted, reported_halt;
    /* Diagnostic sampling only; never controls guest execution or time. */
    bool trace_quiet;
    struct firmware_control control;
    struct firmware_platform_control platform_control;
    struct fmm_paging_policy paging_policy, startup_paging_policy;
    struct firmware_memory memory;
    struct firmware_vm_devices devices;
};
#endif
