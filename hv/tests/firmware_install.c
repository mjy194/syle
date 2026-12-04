#include "../../hvpp/vm/run.h"
#include "../../hvpp/hv/host_lane.h"
#include "../../include/syle/host_ap.h"
#include "../core/firmware_vm.h"
#include "../core/instance.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vm firmware_vm;
static const struct guest_backend fmg_ops;
static const struct hv_instance_resources fmg_resources;
static int host_pool;
static unsigned disk_bytes, bind_calls;
static bool bind_ok;
bool hv_management_register(const struct guest_backend *backend, void *context,
    const struct hv_instance_resources *resources, void *resource_context) {
    assert(resources == &fmg_resources && resource_context == &host_pool);
    assert(backend == &fmg_ops && context == &firmware_vm);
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
static bool fmg_begin_run(void *context){return context==&firmware_vm;}
static enum vm_round_outcome fmg_service_cycle(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining);*used=1;return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_schedule_peers(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining&&*used==1);return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_run_primary(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining&&*used==1);return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_clock_burst(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining&&*used==1);return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_complete_peers(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining&&*used==1);return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_dispatch_primary(void *context,uint64_t remaining,uint64_t *used){
 assert(context==&firmware_vm&&remaining&&*used==1);return VM_ROUND_CONTINUE;
}
bool syle_vm_bind_execution(const struct vm_run_ops *ops,uint64_t budget){
 assert(ops->context==&firmware_vm&&ops->begin==fmg_begin_run&&ops->stages[0]==fmg_service_cycle&&ops->stages[1]==fmg_schedule_peers&&ops->stages[2]==fmg_run_primary&&ops->stages[3]==fmg_clock_burst&&ops->stages[4]==fmg_complete_peers&&ops->stages[5]==fmg_dispatch_primary&&!ops->stages[6]&&budget==64);
 return true;
}
static void log_text(const char *s) { (void)s; }
#include "install.inc"
int main(void) {
    assert(!firmware_managed_install() && !bind_calls);
    disk_bytes = 1;
    firmware_vm.selected_ap = 77; firmware_vm.vcpu_count = 88;
    assert(!firmware_managed_install() && bind_calls == 1);
    assert(firmware_vm.selected_ap == 77 && firmware_vm.vcpu_count == 88);
#ifdef SYLE_NESTED_VMX
    assert(!firmware_vm.nested_current);
#endif
    bind_ok = true;
    assert(firmware_managed_install() && bind_calls == 2);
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
    assert(!firmware_managed_install() && bind_calls == 2);
    assert(firmware_vm.selected_ap == 2 && firmware_vm.vcpu_count == 3);
    puts("firmware install: rejection retention, VM binding and one-time initial state PASS");
}
