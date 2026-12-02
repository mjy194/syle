#include "../arch/x86/vmx/active_vmcs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    struct vmx_active_vmcs cpu = {0}, other = {0}, before;
    assert(vmx_active_vmcs_empty(&cpu));
    assert(!vmx_active_vmcs_slot(&cpu, 0));
    assert(!vmx_active_vmcs_slot(&cpu, 4097));
    uint64_t *first = vmx_active_vmcs_slot(&cpu, 4096);
    assert(first && vmx_active_vmcs_empty(&cpu));
    /* Failed VMPTRLD leaves the reservation uncommitted. */
    before = cpu;
    assert(vmx_active_vmcs_slot(&cpu, 8192));
    assert(!memcmp(&before, &cpu, sizeof cpu));
    *first = 4096;
    uint64_t *second = vmx_active_vmcs_slot(&cpu, 8192);
    assert(second && second != first);
    *second = 8192;
    assert(vmx_active_vmcs_slot(&cpu, 4096) == first);
    assert(vmx_active_vmcs_empty(&other));
    /* Clearing the current VMCS must not hide the old active one. */
    vmx_active_vmcs_clear(&cpu, 8192);
    assert(!vmx_active_vmcs_empty(&cpu));
    vmx_active_vmcs_clear(&cpu, 12288);
    assert(!vmx_active_vmcs_empty(&cpu));
    vmx_active_vmcs_clear(&cpu, 4096);
    assert(vmx_active_vmcs_empty(&cpu));
    for (unsigned i = 0; i < VMX_ACTIVE_VMCS_LIMIT; i++) {
        uint64_t page = (uint64_t)(i + 1) * 4096;
        uint64_t *slot = vmx_active_vmcs_slot(&cpu, page);
        assert(slot); *slot = page;
    }
    before = cpu;
    assert(!vmx_active_vmcs_slot(&cpu, (VMX_ACTIVE_VMCS_LIMIT + 1) * 4096));
    assert(!memcmp(&cpu, &before, sizeof cpu));
    assert(vmx_active_vmcs_slot(&cpu, 4096));
    vmx_active_vmcs_clear(&cpu, 4096);
    uint64_t *slot = vmx_active_vmcs_slot(&cpu, (VMX_ACTIVE_VMCS_LIMIT + 1) * 4096);
    assert(slot); *slot = (VMX_ACTIVE_VMCS_LIMIT + 1) * 4096;
    for (unsigned i = 1; i <= VMX_ACTIVE_VMCS_LIMIT + 1; i++)
        vmx_active_vmcs_clear(&cpu, (uint64_t)i * 4096);
    assert(vmx_active_vmcs_empty(&cpu));
    puts("active VMCS set: noncurrent retention, staged load, independent CPUs, capacity and reuse PASS");
}
