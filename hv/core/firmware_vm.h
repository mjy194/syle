#ifndef SYLE_FIRMWARE_VM_H
#define SYLE_FIRMWARE_VM_H
#include "../../hvpp/vm/runtime_abi.h"
#include "../../hvpp/vm/devices/state.h"
#include "../firmware_memory.h"
#include "../../hvpp/vm/devices/firmware_piix_pm.h"
#include "../../hvpp/vm/devices/firmware_cmos_access.h"
#include "../../hvpp/vm/devices/pci_serial.h"
#include "../firmware_fwcfg_transaction.h"
#include "../../hvpp/vm/devices/pic/masked.h"
#include "../../hvpp/vm/devices/legacy_isa.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
#include "../../hvpp/vm/devices/linux_port80.h"
#include "firmware_control.h"
#include "../platform/control.h"
#include "firmware_vcpu.h"
#include "firmware_ap.h"
#include "firmware_capacity.h"
#include "firmware_smp.h"
#include "firmware_interrupts.h"
#include "firmware_rom.h"
#include "../../hvpp/vm/devices/hpet.h"
#include "../../hvpp/vm/devices/ps2.h"
#include "../../hvpp/vm/devices/ioapic_state.h"
#include "../../include/syle/host_block.h"
#include "../../hvpp/boot/firmware_ram_adapter.h"
#include "../../hvpp/vm/devices/virtio_blk/work.h"
#include "../../hvpp/vm/devices/virtio_blk/access.h"
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../hvpp/vm/devices/virtio_blk/rw_transport.h"
#endif
#include "../firmware_tsc_read.h"
#ifdef SYLE_M2_NESTED
#include "../../hvpp/hv/vmx/nested/vmx_nested_context.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_engine.h"
#endif

/* Platform adapters borrow the VM-owned device bank. Disk bindings and
 * firmware assembly state remain here until their explicit close succeeds.
 * Never clear this adapter while memory or device DMA remains owned. */
#ifdef SYLE_FIRMWARE_PERSISTENT
typedef struct vrwt firmware_disk_device;
#else
typedef struct vrt firmware_disk_device;
#endif
struct firmware_vm_devices {
    struct vm_device_state *state; /* Borrowed from the VM-owned device collection. */
    /* The adapter borrows VM RAM and must be aborted before RAM teardown. */
    firmware_disk_device *disk; /* Borrowed selected transport in state. */
    struct vfr disk_ram;
    /* Binding and selected driver survive together until close succeeds.
     * Warm restart deliberately retains this binding under the old policy. */
    struct host_block_binding backing;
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
    struct vmx_nested_engine nested_engine;
    struct syle_nested_ops nested_ops;
    bool nested_enabled;
#endif
    /* Shared time origin used by BSP, AP and nested execution. This legacy
     * adapter also retains BSP sampling/adjustment receipts; AP adjustments
     * remain per-AP. Do not reset while any vCPU can still execute. */
    struct ftsc_state tsc;
    struct firmware_smp_state smp;
    struct firmware_interrupt_runtime interrupts;
    struct firmware_rom_observation rom;
    struct syle_vm_handle vm_handle;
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
static inline void firmware_vm_bind_devices(struct firmware_vm *vm,struct vm_device_state *state){
 vm->devices.state=state;
#ifdef SYLE_FIRMWARE_PERSISTENT
 vm->devices.disk=state?&state->disk_writable:0;
#else
 vm->devices.disk=state?&state->disk_readonly:0;
#endif
}
#endif
