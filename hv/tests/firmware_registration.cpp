#include "../../hvpp/vmm.hpp"
namespace syle { vmm &management() noexcept; }
#include "../../hvpp/hv/host/host_lane.h"
#include "../../hvpp/mach/firmware_machine.h"
#include "../../hvpp/vm/run.h"
#include "../../hvpp/vm/uefi_round_driver.h"
#include <cassert>
#include <cstdio>

extern "C" {
#include "../../include/syle/host_ap.h"
#include "../core/firmware_vm_backing.h"
#include "../core/instance.h"
#include "../mach_profile.h"
#include "../uefi_control_abi.h"
}

#ifndef SYLE_GUEST_VCPU_COUNT
#define SYLE_GUEST_VCPU_COUNT 1u
#endif

namespace {
    firmware_memory vm_mem_backing{};
    firmware_vm_devices vm_dev_backing{};
    firmware_vm firmware_vm_inst{};
    const uint8_t disk_data[] = {0};
    const uint8_t *disk_bytes = disk_data;
    unsigned prepares{}, releases{}, acquires{}, closes{};
    uint64_t observed{};
    const sg_memory_ops fixture_memory{};

    void fixture_fatal() { assert(false); }
    bool begin_fn(void *ctx) { return ctx == &firmware_vm_inst; }

    void installed_fn(void *ctx) {
        assert(ctx == &firmware_vm_inst);
        firmware_vm_inst.selected_ap = 1;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
        firmware_vm_inst.vcpu_count = 0;
#else
        firmware_vm_inst.vcpu_count = SYLE_GUEST_VCPU_COUNT;
#endif
#ifdef SYLE_NESTED_VMX
        firmware_vm_inst.nested_current = firmware_vm_inst.nested;
#endif
    }

    vm_round_outcome fixture_step(void *ctx, uint64_t remaining, uint64_t *used) {
        assert(ctx == &firmware_vm_inst && remaining && !*used);
        ++observed;
        *used = 1;
        return VM_ROUND_CONTINUE;
    }

    bool snapshot_fn(void *ctx, uint64_t *hash) {
        assert(ctx == &firmware_vm_inst);
        *hash = 42;
        return true;
    }

    int fake_prepare(void *context, uint64_t profile) {
        assert(context == &firmware_vm_inst && profile == 1);
        assert(firmware_vm_inst.control.installed && firmware_vm_inst.selected_ap == 1);
#ifdef SYLE_NESTED_VMX
        assert(firmware_vm_inst.nested_current == firmware_vm_inst.nested);
#endif
        assert(syle::management().create_devices());
        firmware_vm_inst.control.prepared = true;
        prepares++;
        return 0;
    }

    int fake_stop(void *context) {
        assert(context == &firmware_vm_inst);
        return 0;
    }

    int fake_start(void *context) {
        assert(context == &firmware_vm_inst);
        vm_run_result result{VM_ROUND_FAILED, 0};
        assert(!syle::management().run(syle_uefi_control_provider(), result) && result.outcome == VM_ROUND_FAILED);
        assert(syle::management().run(&firmware_vm_inst, result) && result.consumed == 64 && result.outcome == VM_ROUND_YIELD);
        assert(observed == 64);
        assert(hv_disable() == -SYLE_GUEST_EBUSY);
        return 0;
    }

    int fake_release(void *context) {
        assert(context == &firmware_vm_inst);
        assert(syle::management().unbind_devices());
        releases++;
        return 0;
    }

    syle_uefi_control_io fixture_io{};
    syle_machine_control fixture_machine{};
}  // namespace

extern "C" {
bool test_lane_read(uint32_t lane, uint32_t field, uint64_t *out) {
    assert(lane == 0 && field == 0x681e);
    *out = 0x1234;
    return true;
}
bool test_lane_write(uint32_t lane, uint32_t field, uint64_t value) {
    assert(lane == 0 && field == 0x681e && value == 0x1234);
    return true;
}
const syle_mach_profile *syle_mach_active_profile(void) {
    static const syle_mach_profile fixture{};
    return &fixture;
}
bool syle_uefi_round_bind(firmware_vm *vm, vm_run_ops *ops) {
    assert(vm == &firmware_vm_inst && ops);
    *ops = {};
    ops->context = vm;
    ops->begin = begin_fn;
    ops->stages[0] = fixture_step;
    return true;
}
void syle_round_failure(firmware_vm *vm, unsigned line) { assert(vm == &firmware_vm_inst && line != 0); }
void log_text(const char *s) { (void)s; }
void log_hex(uint64_t v) { (void)v; }
int syle_machine_create(const syle_machine_control *m, uint64_t config) {
    assert(m == &fixture_machine);
    return fake_prepare(m->vm, config);
}
int syle_machine_stop(const syle_machine_control *m) {
    assert(m == &fixture_machine);
    return fake_stop(m->vm);
}
int syle_machine_release(const syle_machine_control *m) {
    assert(m == &fixture_machine);
    return fake_release(m->vm);
}
syle_uefi_control_io *syle_uefi_control_provider(void) { return &fixture_io; }
void test_host_cpus(bool acquire) { if (acquire) acquires++; else closes++; }
}

int main() {
    firmware_vm_inst.memory = &vm_mem_backing;
    firmware_vm_inst.devices = &vm_dev_backing;
    fixture_machine.vm = &firmware_vm_inst;
    fixture_machine.io = &fixture_io;
    fixture_io.ctx = &firmware_vm_inst;
    fixture_io.state = &firmware_vm_inst.control;
    fixture_io.entry_observed = &observed;
    fixture_io.memory_ops = &fixture_memory;
    fixture_io.bsp_native = &firmware_vm_inst.bsp.native;
    fixture_io.bsp_host_dirty = &firmware_vm_inst.bsp.state.host_dirty;
    fixture_io.fatal = fixture_fatal;
    fixture_io.disk_seed = &disk_bytes;
    fixture_io.installed = installed_fn;
    fixture_io.machine = &fixture_machine;
    fixture_io.start = fake_start;
    fixture_io.snapshot = snapshot_fn;

    assert(syle_uefi_machine_install());
    assert(firmware_vm_inst.vmm_owner == &syle::management());
    assert(syle::management().arch().is_ready());
    assert(syle::management().arch().vendor() == syle::hv_vendor::intel_vmx);
    assert(syle::management().arch().host().pages.alloc_page != nullptr);
    assert(syle::management().arch().host().pages.free_page != nullptr);
    assert(syle::management().arch().host().smp.pcpu_count != nullptr);
    assert(syle::management().arch().host().smp.broadcast_invept != nullptr);
    uint64_t value = 0;
    assert(syle_hv_read_lane(0, 0x681e, &value) && value == 0x1234);
    assert(syle_hv_write_lane(0, 0x681e, value));
    assert(!prepares && !releases && !acquires && !closes);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(!syle_uefi_machine_install());
    assert(hv_enable() == 0 && hv_enable() == 0 && acquires == 1);
    vm_run_result rejected{VM_ROUND_FAILED, 0};
    assert(!syle::management().run(&firmware_vm_inst, rejected) && rejected.outcome == VM_ROUND_FAILED);
    int64_t handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 1);
    assert(hv_management_call(SYLE_GUEST_START, handle, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STOP, handle, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(releases == 1 && acquires == 1 && closes == 0);
    assert(!syle::management().run(&firmware_vm_inst, rejected) && rejected.outcome == VM_ROUND_FAILED);
    handle = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(handle > 0 && prepares == 2 && acquires == 1 && closes == 0);
    assert(hv_disable() == 0 && releases == 2 && closes == 1);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 1) == -SYLE_GUEST_ENOTSUP);
    assert(hv_enable() == 0);
    int64_t next = hv_management_call(SYLE_GUEST_CREATE, 0, 1);
    assert(next > handle && prepares == 3);
    assert(hv_management_exit() == 0 && releases == 3 && acquires == 2 && closes == 2);
    assert(!syle::management().arch().is_ready());
    assert(syle::management().arch().active_mems() == 0u);
    assert(!syle_uefi_machine_install());
    assert(hv_enable() == -SYLE_GUEST_ENOTSUP);
    std::puts("firmware registration: disabled admission, explicit enable, drain/re-enable and final exit PASS");
    return 0;
}
