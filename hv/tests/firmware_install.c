#include "../mach_profile.h"
#include "../../hvpp/vm/run.h"
#include "../../hvpp/hv/host_lane.h"
#include "../../include/syle/host_ap.h"
#include "firmware_vm_fixture.h"
#include "../core/instance.h"
#include "../uefi_control_abi.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(firmware_vm,0);
static const struct hv_instance_resources fmg_resources;
static int host_pool;
static unsigned disk_bytes, bind_calls;
static bool bind_ok;
bool hv_management_register(const struct guest_backend *backend, void *context,
    const struct hv_instance_resources *resources, void *resource_context) {
    assert(resources == &syle_uefi_control_provider()->resources && resource_context == &host_pool);
    assert(backend && context == &syle_uefi_control_provider()->round);
    assert(!firmware_vm.control.installed);
    bind_calls++;
    return bind_ok;
}
static bool fmg_lane_read(void *ctx,uint32_t lane,uint32_t field,uint64_t *out){
 assert(ctx==&host_pool&&lane==0&&field==0x681e);*out=0x1234;return true;
}
static bool fmg_lane_write(void *ctx,uint32_t lane,uint32_t field,uint64_t value){
 assert(ctx==&host_pool&&lane==0&&field==0x681e&&value==0x1234);return true;
}
bool syle_hv_bind_lane_access(uint32_t count,const struct syle_host_lane_access *access){
 assert(count&&access->context==&host_pool&&access->read==fmg_lane_read&&access->write==fmg_lane_write);
 return true;
}
static int fake_prepare(void *ctx, uint64_t profile) { (void)ctx; (void)profile; return 0; }
static int fake_start(void *ctx) { (void)ctx; return 0; }
static int fake_stop(void *ctx) { (void)ctx; return 0; }
static int fake_release(void *ctx) { (void)ctx; return 0; }
#include "uefi_provider_fixture.h"
bool syle_vm_ctx_burst(struct syle_vm_handle vm, const struct vm_burst_ops *ops, uint32_t limit,
                       uint64_t *observed, uint64_t *consumed) {
    (void)vm; (void)ops; (void)limit; (void)observed; (void)consumed;
    assert(0); return false;
}
bool syle_vm_run(void *context, struct vm_run_result *out) {
    assert(context == &syle_uefi_control_provider()->round);
    *out = (struct vm_run_result){VM_ROUND_YIELD, 64};
    return true;
}
bool syle_vm_bind_execution(const struct vm_run_ops *ops, uint64_t budget) {
    assert(ops->context == &syle_uefi_control_provider()->round && budget == 64);
    assert(ops->begin(ops->context));
    uint64_t used = 0;
    assert(ops->completion_allowance == 3);
    for (unsigned i = 0; i < 6; ++i)
        assert(ops->stages[i](ops->context, budget, &used) == VM_ROUND_CONTINUE);
    assert(used == 1 && !pending && !ops->stages[6]);
    return true;
}
int main(void) {
    /* Before reserve, a dynamic guest count may still be zero. Install must
     * nevertheless project the valid lane count, and reserve will fill vCPUs. */
    const struct syle_mach_profile build = {.host_parallel=true,.guest_smp=true,.nested_vmx=true,
        .full_pc_acpi=true,.passthrough_default=true,.warm_restart=true,.msr_bmp=true,.tsc_sync=true,.s5_menu=true};
    struct syle_uefi_control_profile dynamic = {0};
    assert(syle_uefi_project_profile(&dynamic,&build,0,5,true));
    assert(dynamic.lane_count==5 && !dynamic.machine.vcpu_count);
    assert(dynamic.machine.profile.acpi_profile==SYLE_ACPI_PROFILE_FULL_PC && dynamic.machine.nested_enabled &&
           dynamic.machine.passthrough_enabled && dynamic.machine.allow_warm_reset);
    assert(dynamic.machine.msr_bmp && !dynamic.machine.high_ram &&
           dynamic.machine.tsc_sync && dynamic.machine.s5_menu);
    assert(syle_uefi_project_profile(&dynamic,&build,4,5,false) && dynamic.machine.vcpu_count==4 &&
           !dynamic.machine.nested_enabled);

    assert(!syle_uefi_machine_install() && !bind_calls);
    disk_bytes = 1;
    firmware_vm.selected_ap = 77; firmware_vm.vcpu_count = 88;
    assert(!syle_uefi_machine_install() && bind_calls == 1);
    assert(firmware_vm.selected_ap == 77 && firmware_vm.vcpu_count == 88);
#ifdef SYLE_NESTED_VMX
    assert(!firmware_vm.nested_current);
#endif
    bind_ok = true;
    assert(syle_uefi_machine_install() && bind_calls == 2);
    assert(firmware_vm.control.installed && firmware_vm.selected_ap == 1);
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
    assert(firmware_vm.vcpu_count == 0);
#else
    assert(firmware_vm.vcpu_count == SYLE_GUEST_VCPU_COUNT);
#endif
#ifdef SYLE_NESTED_VMX
    assert(firmware_vm.nested_current == firmware_vm.nested);
#endif
    firmware_vm.selected_ap = 2; firmware_vm.vcpu_count = 3;
    assert(!syle_uefi_machine_install() && bind_calls == 2);
    assert(firmware_vm.selected_ap == 2 && firmware_vm.vcpu_count == 3);
    puts("firmware install: rejection retention, VM binding and one-time initial state PASS");
}
