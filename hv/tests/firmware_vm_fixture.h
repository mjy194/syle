#pragma once
#include "../core/firmware_vm_backing.h"
#include <string.h>

/* Tests own their banks and may reset only after their mock resources are idle. */
#ifdef SYLE_GUEST_SMP
#define VM_TEST_AP(name) static struct firmware_ap_cpu name##_vm_ap_backing[FW_CPU_CAPACITY-1];
#define VM_TEST_AP_BIND(name) .aps=name##_vm_ap_backing,
#else
#define VM_TEST_AP(name)
#define VM_TEST_AP_BIND(name)
#endif
#define VM_TEST_FIXTURE(name, dev) \
 static struct firmware_memory name##_vm_mem_backing; \
 static struct firmware_vm_devices name##_vm_dev_backing={.state=dev}; \
 VM_TEST_AP(name) \
 static struct firmware_vm name={.memory=&name##_vm_mem_backing,.devices=&name##_vm_dev_backing,VM_TEST_AP_BIND(name)}
static inline void vm_test_reset(struct firmware_vm *vm, struct vm_device_state *state) {
    struct firmware_memory *mem=vm->memory;
    struct firmware_vm_devices *dev=vm->devices;
    struct firmware_ap_cpu *aps=vm->aps;
    memset(vm,0,sizeof *vm);
    memset(mem,0,sizeof *mem);
    memset(dev,0,sizeof *dev);
#ifdef SYLE_GUEST_SMP
    if (aps) memset(aps,0,(FW_CPU_CAPACITY-1)*sizeof *aps);
#endif
    vm->memory=mem;
    vm->devices=dev;
    vm->aps=aps;
    dev->state=state;
}
