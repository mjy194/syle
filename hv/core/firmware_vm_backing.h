#ifndef SYLE_FIRMWARE_VM_BACKING_H
#define SYLE_FIRMWARE_VM_BACKING_H
#include "firmware_vm.h"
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
#include "../../hvpp/vm/devices/virtio_blk/ram_adapter.h"
#include "../../hvpp/vm/devices/virtio_blk/work.h"
#include "../../hvpp/vm/devices/virtio_blk/access.h"
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../hvpp/vm/devices/virtio_blk/rw_transport.h"
#endif
#include "../firmware_tsc_read.h"
#ifdef SYLE_NESTED_VMX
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
static inline void firmware_vm_bind_devices(struct firmware_vm *vm,struct vm_device_state *state){
 vm->devices->state=state;
#ifdef SYLE_FIRMWARE_PERSISTENT
 vm->devices->disk=state?&state->disk_writable:0;
#else
 vm->devices->disk=state?&state->disk_readonly:0;
#endif
}
#endif
