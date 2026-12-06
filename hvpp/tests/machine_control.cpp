#include "../mach/firmware_machine.h"
#include "../mach/umach.hpp"
#include "../hv/host_mp.hpp"

#include <cassert>
#include <cstdio>

extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
#include "../../hv/mach_profile.h"
#include "../../hv/uefi_control_abi.h"
#include "../../include/syle/guest_control.h"
#include "../../include/syle/host_context.h"
#include "../../include/syle/host_pointer.h"
}

namespace {
    firmware_memory mem{};
    vm_device_state devices{};
    firmware_vm_devices backing{};
    firmware_vm vm{};
    syle_uefi_control_io ctl{};
    syle_mach_profile build{};
    unsigned enters, leaves, stage, present, shootdowns;
    bool active, warm, restart, deny_entry, deny_detach;

    bool enter(host_context *) {
        assert(!active);
        ++enters;
        return active = !deny_entry;
    }
    void leave(host_context *) {
        assert(active);
        ++leaves;
        active = false;
    }
    bool clean(const firmware_vm *v) { return v == &vm && active; }
    void bad() { assert(false); }
    bool detach(firmware_vm *v) {
        assert(active && stage == 2 && v == &vm);
        stage = 3;
        return !deny_detach;
    }
    void released(firmware_vm *v, uint64_t reads, uint64_t writes, uint64_t flushes) {
        assert(active && stage == 5 && v == &vm && reads == 0 && writes == 0 && flushes == 0);
        assert(!backing.disk_ram.active && !devices.disk_attached);
        stage = 6;
    }
}

const syle_mach_profile *syle_mach_active_profile() { return &build; }
int syle_uefi_control_prepare(syle_uefi_control_io *v, uint64_t profile) {
    assert(v == &ctl && active && (profile == SYLE_GUEST_BOOT_PROFILE || profile == SYLE_GUEST_NESTED_BOOT_PROFILE));
    assert(!restart || (stage == 6 && warm));
    stage = 1;
    return 0;
}
int syle_uefi_control_stop(syle_uefi_control_io *v) {
    assert(active && v == &ctl && stage == 1);
    return 0;
}
int syle_firmware_start(firmware_vm *v, syle_firmware_start_state *, const syle_firmware_start_io *, bool *again) {
    assert(active && v == &vm && stage == 1);
    *again = restart;
    return 0;
}
syle_firmware_release_phase syle_firmware_release_prepare(firmware_vm *v, const syle_firmware_release_io *) {
    assert(active && stage == 1 && v == &vm && (!restart || warm));
    stage = 2;
    return SYLE_FIRMWARE_RELEASE_READY;
}
bool syle_firmware_work_idle(const firmware_vm *) { return stage == 3; }
void vfr_abort(vfr *v) {
    assert(v == &backing.disk_ram && stage == 3);
    v->active = false;
    stage = 4;
}
syle_firmware_release_phase syle_firmware_release_finish(firmware_vm *v, const syle_firmware_release_io *) {
    assert(active && stage == 4 && v == &vm);
    stage = 5;
    return SYLE_FIRMWARE_RELEASE_READY;
}
void syle_uefi_control_retire(syle_uefi_control_io *v) {
    assert(active && stage == 6 && v == &ctl);
}
bool host_pointer_present() { return present != 0; }
bool host_pointer_read(host_pointer_sample *v) {
    assert(active);
    v->buttons = present == 2 ? 1 : 0;
    return true;
}

bool syle::hv_runtime::invalidate_root(uint64_t root) noexcept {
    assert(root == mem.eptp);
    ++shootdowns;
    return true;
}

int main() {
    backing.state = &devices;
    vm.devices = &backing;
    vm.memory = &mem;
    mem.eptp = 0x201e;
    syle_machine_sync sync{.vm = &vm, .host_aps = 0, .guest_aps = 0, .armed_rip = 0, .controller = [](void *v) { return v == &vm; },
                           .host_ap_ready = nullptr};
    assert(!syle_machine_memory_invalidate(&sync, nullptr, &mem, mem.eptp));
    assert(!syle_machine_memory_invalidate(&sync, &vm, &mem, mem.eptp + 1));
    vm.bsp.state.host_dirty = true;
    assert(!syle_machine_memory_invalidate(&sync, &vm, &mem, mem.eptp) && !shootdowns);
    vm.bsp.state.host_dirty = false;
    assert(syle_machine_memory_invalidate(&sync, &vm, &mem, mem.eptp) && shootdowns == 1);
    const syle_firmware_release_io release{};
    const syle_machine_control controller{
        .vm = &vm,
        .io = &ctl,
        .enter = enter,
        .leave = leave,
        .clean = clean,
        .fatal = bad,
        .warm = &warm,
        .release = &release,
        .detach_execution = detach,
        .released = released,
    };
    const auto ps2 = [](uint16_t) -> uint8_t { return 0xff; };
    bool mouse_down = false;
    assert(syle_machine_power_menu_key(&controller, ps2, &mouse_down) == -1 && !enters);
    build.s5_menu = true;
    present = 2;
    assert(syle_machine_power_menu_key(&controller, ps2, &mouse_down) == '1' && mouse_down);
    assert(syle_machine_power_menu_key(&controller, ps2, &mouse_down) == -1 && enters == leaves);
    deny_entry = true;
    assert(syle_machine_create(&controller, SYLE_GUEST_BOOT_PROFILE) == 1 && !active && enters == leaves + 1);
    deny_entry = false;
    assert(syle_machine_create(&controller, SYLE_GUEST_BOOT_PROFILE) == 0 && !active);
    assert(syle_machine_stop(&controller) == 0 && !active);
    syle_firmware_start_state state{};
    const syle_firmware_start_io start{};
    assert(syle_machine_start(&controller, &state, &start) == 0 && stage == 1);
    restart = true;
    assert(syle_machine_start(&controller, &state, &start) == 1 && stage == 1 && !warm && !active);
    build.warm_restart = true;
    devices.disk_attached = true;
    backing.disk_ram.active = true;
    vm.nested_enabled = true;
    assert(syle_machine_start(&controller, &state, &start) == 0 && stage == 1 && !warm && !active);
    restart = false;
    deny_detach = true;
    assert(syle_machine_release(&controller) == 1 && stage == 3 && !active && enters == leaves + 1);
    std::puts("Machine scope: capability menu, CREATE/STOP, S5 warm release/create and failed detach PASS");
}
