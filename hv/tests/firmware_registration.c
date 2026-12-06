#include "../../hvpp/vm/run.h"
#include "../../hvpp/hv/host_lane.h"
#include "../../include/syle/host_ap.h"
#include "firmware_vm_fixture.h"
#include "../core/instance.h"
#include "../uefi_control_abi.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(firmware_vm,0);
static const uint8_t disk_data[] = {0};
static const uint8_t *disk_bytes = disk_data;
static unsigned prepares, releases, acquires, closes;
static uint64_t observed;
static int fake_prepare(void *context, uint64_t profile) {
    assert(context == &firmware_vm && profile == 1);
    assert(firmware_vm.control.installed && firmware_vm.selected_ap == 1);
#ifdef SYLE_NESTED_VMX
    assert(firmware_vm.nested_current == firmware_vm.nested);
#endif
    assert(syle_vm_create_devices());
    firmware_vm.control.prepared = true;
    prepares++;
    return 0;
}
static int fake_stop(void *context) { assert(context == &firmware_vm); return 0; }
static int fake_start(void *context){
 assert(context == &firmware_vm);
 struct vm_run_result result;
 assert(!syle_vm_run(syle_uefi_control_provider(),&result)&&result.outcome==VM_ROUND_FAILED);
 assert(syle_vm_run(&firmware_vm,&result)&&result.consumed==64&&result.outcome==VM_ROUND_YIELD);
 assert(observed == 64);
 assert(hv_disable()==-SYLE_GUEST_EBUSY);return 0;
}
static int fake_release(void *context) { assert(context == &firmware_vm); assert(syle_vm_unbind_devices()); releases++; return 0; }
bool test_lane_read(uint32_t lane,uint32_t field,uint64_t *out){
 assert(lane==0&&field==0x681e);*out=0x1234;return true;
}
bool test_lane_write(uint32_t lane,uint32_t field,uint64_t value){
 assert(lane==0&&field==0x681e&&value==0x1234);return true;
}
#include "uefi_provider_fixture.h"
void test_host_cpus(bool acquire) { if (acquire) acquires++; else closes++; }
int main(void) {
    assert(syle_uefi_machine_install());
    uint64_t value=0;
    assert(syle_hv_read_lane(0,0x681e,&value)&&value==0x1234);
    assert(syle_hv_write_lane(0,0x681e,value));
    assert(!prepares && !releases && !acquires && !closes);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(!syle_uefi_machine_install());
    assert(hv_enable() == 0 && hv_enable() == 0 && acquires == 1);
    struct vm_run_result rejected;
    assert(!syle_vm_run(&firmware_vm,&rejected)&&rejected.outcome==VM_ROUND_FAILED);
    int64_t handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 1);
    assert(hv_management_call(SYLE_GUEST_START,handle,0)==0);
    assert(hv_management_call(SYLE_GUEST_STOP,handle,0)==0);
    assert(hv_management_call(SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(releases == 1 && acquires == 1 && closes == 0);
    assert(!syle_vm_run(&firmware_vm,&rejected)&&rejected.outcome==VM_ROUND_FAILED);
    handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 2 && acquires == 1 && closes == 0);
    assert(hv_disable() == 0 && releases == 2 && closes == 1);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(hv_enable() == 0);
    int64_t next = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(next > handle && prepares == 3);
    assert(hv_management_exit() == 0 && releases == 3 && acquires == 2 && closes == 2);
    assert(!syle_uefi_machine_install());
    assert(hv_enable() == -SYLE_GUEST_ENOTSUP);
    puts("firmware registration: disabled admission, explicit enable, drain/re-enable and final exit PASS");
}
