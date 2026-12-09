#ifndef SYLE_FIRMWARE_VM_H
#define SYLE_FIRMWARE_VM_H
#include "../../hvpp/vm/runtime_abi.h"
#include "../../hvpp/hv/abi/nested_ops.h"
#include "../firmware_tsc_read.h"
#include "firmware_control.h"
#include "../platform/control.h"
#include "firmware_vcpu.h"
#include "firmware_smp.h"
#include "firmware_interrupts.h"
#include "firmware_rom.h"

struct firmware_ap_cpu;
struct firmware_memory;
struct firmware_vm_devices;
struct nested_l1_context;
struct vmx_nested_engine;

/* Fixed Machine/VM state ABI. The serialized owner's static backings are
 * bound before any operation and kept at stable addresses through release.
 * A null AP/nested backing means that capacity does not exist. Never copy
 * a bound VM, or clear/rebind these pointers while execution can borrow them. */
struct firmware_vm {
    struct firmware_vcpu_execution bsp;
    struct ftsc_state tsc;
    struct firmware_smp_state smp;
    uint64_t observed_exits; /* One counter for execution, STOP and resume. */
    struct firmware_interrupt_runtime interrupts;
    struct firmware_rom_observation rom;
    struct syle_vm_handle vm_handle;
    unsigned vcpu_count, selected_ap;
    bool bsp_halted, reported_halt;
    bool trace_quiet; /* Diagnostic only. */
    struct firmware_control control;
    struct firmware_platform_control platform_control;
    struct fmm_paging_policy paging_policy, startup_paging_policy;
    struct firmware_memory *memory;
    void *vmm_owner;
    void *memory_binding;
    struct firmware_vm_devices *devices;
    struct firmware_ap_cpu *aps;
    struct nested_l1_context *nested, *nested_current;
    struct vmx_nested_engine *nested_engine;
    struct syle_nested_ops nested_ops;
    bool nested_enabled;
};
#endif
