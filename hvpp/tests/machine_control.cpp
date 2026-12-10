#include "../mach/firmware_machine.h"
#include "../mach/mach_mem_api.h"
#include "../mach/umach.hpp"
#include "../hv/host/host_mp.h"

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
    bool (*g_detach_close_hook)(void *, unsigned, lvs_state *) = nullptr;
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

volatile uint64_t lvn_armed_rip = 0;
static fwm_cpp_lifecycle_ops captured_memory{};
static firmware_disk_device fake_disk{};
static bool pt_busy = false, dma_busy = false, quiesce_ok = true;
static bool stub_pt_active() { return pt_busy; }
static bool stub_dma_active() { return dma_busy; }
static bool stub_quiesce_dma() { return quiesce_ok; }

extern "C" {
vm_device_state *syle_vm_create_devices() { return &devices; }
bool syle_firmware_reserve(firmware_vm *v, uint64_t, bool *, uint64_t *, const syle_firmware_reserve_ops *o) {
    assert(v == &vm && o && o->memory);
    captured_memory = *o->memory;
    return true;
}
}

bool syle::hv_runtime::invalidate_root(uint64_t root) noexcept {
    assert(root == mem.eptp);
    ++shootdowns;
    return true;
}

extern "C" bool syle_test_vmm_close_cpu(void *vmm_owner, unsigned id, struct lvs_state *state) {
    return g_detach_close_hook ? g_detach_close_hook(vmm_owner, id, state) : true;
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
    // Verify syle_machine_reserve_runtime owns fwm_cpp_lifecycle_ops directly and reads live lvn_armed_rip / vcpu_count.
    static firmware_ap_cpu aps[3]{};
    vm.aps = aps;
    backing.disk = &fake_disk;
    lvh_context bsp_host{};
    bsp_host.vmcs.detached = true;
    bool res_ready = true;
    syle_machine_host reserve_host{};
    reserve_host.bsp = &bsp_host;
    reserve_host.cpus = 1;
    const syle_machine_reserve reserve{
        .host = reserve_host,
        .sync = {.vm = &vm, .host_aps = 0, .guest_aps = 0, .armed_rip = 0,
                 .controller = [](void *v) { return v == &vm; }, .host_ap_ready = nullptr},
        .host_vcpus = 0, .vcpu_default = 1, .vcpu_capacity = 4, .nested_capacity = 0,
        .memory_layout_size = sizeof(firmware_memory), .disk_layout_size = sizeof(firmware_disk_device),
        .resources_ready = &res_ready, .retain = false,
        .pt_active = stub_pt_active, .dma_active = stub_dma_active, .quiesce_dma = stub_quiesce_dma,
        .fresh = nullptr, .display_reset = nullptr,
    };
    stage = 3; // syle_firmware_work_idle returns true when stage == 3
    bool retain_out = false;
    uint64_t baseline_out = 0;
    assert(syle_machine_reserve_runtime(&vm, SYLE_GUEST_BOOT_PROFILE, &retain_out, &baseline_out, &reserve));
    assert(captured_memory.context == &vm && captured_memory.can_release && captured_memory.can_retain &&
           captured_memory.quiescent && captured_memory.invalidate);
    // Live lvn_armed_rip blocks quiescent & invalidate even though sync.armed_rip was 0 at reserve.
    lvn_armed_rip = 0x1000;
    assert(!captured_memory.quiescent(&vm, &mem));
    assert(!captured_memory.invalidate(&vm, &mem, mem.eptp));
    lvn_armed_rip = 0;
    assert(captured_memory.quiescent(&vm, &mem));
    assert(captured_memory.invalidate(&vm, &mem, mem.eptp) && shootdowns == 2);
    // Live vcpu_count update after reserve is honored by can_release/can_retain.
    build.guest_smp = true;
    vm.vcpu_count = 3;
    vm.aps[1].page = 0x5000;
    assert(!captured_memory.can_release(&vm, &mem));
    assert(!captured_memory.can_retain(&vm, &mem));
    vm.aps[1].page = 0;
    pt_busy = true;
    assert(!captured_memory.can_release(&vm, &mem));
    pt_busy = false;
    assert(captured_memory.can_release(&vm, &mem));
    quiesce_ok = false;
    assert(!captured_memory.can_retain(&vm, &mem));
    quiesce_ok = true;
    assert(captured_memory.can_retain(&vm, &mem));

    {
        struct detach_mock {
            unsigned seq = 0, ap_tprs = 0, ap_cpus = 0, bsp_cpus = 0, smp_resets = 0, gfx = 0;
            bool fail_ap_cpu = false, fail_bsp_vmcs = false, fail_bsp_cpu = false;
        } dm{};
        firmware_vm dvm{};
        firmware_ap_cpu daps[2]{};
        daps[0].page = 0x1000u; daps[1].page = 0x2000u;
        dvm.aps = daps;
        dvm.vmm_owner = &dm;
        g_detach_close_hook = [](void *owner, unsigned id, lvs_state *) -> bool {
            auto *m = static_cast<detach_mock *>(owner);
            if (!m)
                return false;
            if (id == 0u) {
                ++m->bsp_cpus;
                return !m->fail_bsp_cpu;
            }
            ++m->ap_cpus;
            return !m->fail_ap_cpu;
        };
        syle_machine_detach_ops dops{};
        dops.vm = &dvm; dops.ctx = &dm; dops.vcpu_count = 3u;
        dops.report_smp_clock = [](void *c) { assert(static_cast<detach_mock *>(c)->seq++ == 0u); };
        dops.report_l1_latency = [](void *c) { assert(static_cast<detach_mock *>(c)->seq++ == 1u); };
        dops.drop_nested = [](void *c) { assert(static_cast<detach_mock *>(c)->seq++ == 2u); };
        dops.release_aps_host = [](void *c) -> bool { assert(static_cast<detach_mock *>(c)->seq++ == 3u); return true; };
        dops.release_ap_tpr = [](void *c, unsigned) -> bool { ++static_cast<detach_mock *>(c)->ap_tprs; return true; };
        dops.reset_smp_state = [](void *c) { ++static_cast<detach_mock *>(c)->smp_resets; };
        dops.stop_fast_reference = [](void *) -> bool { return true; };
        dops.release_bsp_vmcs = [](void *c) -> bool { return !static_cast<detach_mock *>(c)->fail_bsp_vmcs; };
        dops.release_msr_lists = [](void *) -> bool { return true; };
        dops.release_bsp_tpr = [](void *) -> bool { return true; };
        dops.revoke_graphics = [](void *c) { ++static_cast<detach_mock *>(c)->gfx; };
        assert(!syle_machine_detach_execution(nullptr));
        assert(syle_machine_detach_execution(&dops));
        assert(dm.seq == 4u && dm.ap_tprs == 2u && dm.ap_cpus == 2u && dm.bsp_cpus == 1u &&
               dm.smp_resets == 1u && dm.gfx == 1u && daps[0].page == 0u && daps[1].page == 0u);
        dm = {}; dm.fail_ap_cpu = true;
        assert(!syle_machine_detach_execution(&dops) && dm.ap_cpus == 1u && dm.bsp_cpus == 0u && dm.smp_resets == 0u && dm.gfx == 0u);
        dm = {}; dm.fail_bsp_vmcs = true;
        assert(!syle_machine_detach_execution(&dops) && dm.smp_resets == 1u && dm.bsp_cpus == 0u && dm.gfx == 0u);
        dm = {}; dm.fail_bsp_cpu = true;
        assert(!syle_machine_detach_execution(&dops) && dm.bsp_cpus == 1u && dm.gfx == 0u);
        // Incomplete SMP detach table must fail closed with zero callbacks invoked.
        dm = {};
        auto bad_smp = dops; bad_smp.vm = nullptr;
        assert(!syle_machine_detach_execution(&bad_smp) && dm.seq == 0u && dm.ap_tprs == 0u && dm.smp_resets == 0u && dm.gfx == 0u);
        dvm.aps = nullptr;
        assert(!syle_machine_detach_execution(&dops) && dm.seq == 0u && dm.ap_tprs == 0u && dm.smp_resets == 0u && dm.gfx == 0u);
        dvm.aps = daps;
        bad_smp = dops; bad_smp.release_aps_host = nullptr;
        assert(!syle_machine_detach_execution(&bad_smp) && dm.seq == 0u && dm.gfx == 0u);
        bad_smp = dops; bad_smp.reset_smp_state = nullptr;
        assert(!syle_machine_detach_execution(&bad_smp) && dm.seq == 0u && dm.gfx == 0u);
        // Single-vCPU path without AP callbacks succeeds cleanly.
        dm = {};
        dvm.aps = nullptr;
        syle_machine_detach_ops up{};
        up.vm = &dvm; up.ctx = &dm; up.vcpu_count = 1u;
        up.release_bsp_vmcs = [](void *) -> bool { return true; };
        assert(syle_machine_detach_execution(&up) && dm.bsp_cpus == 1u);
        g_detach_close_hook = nullptr;
    }
    {
        /* syle_machine_platform_poweroff: fail-closed preflight, persistent storage errors, KVM vs bare-metal CF9. */
        struct pw_mock {
            unsigned out_calls{0}, log_calls{0}, pt_status{0}, flush_calls{0}, quiesce_calls{0}, ckpt_calls{0}, pt_shut{0}, cf9_calls{0};
            bool fail_flush{false}, fail_quiesce{false}, fail_shut{false}, is_kvm{false};
        } pm{};
        static pw_mock *g_pw = nullptr;
        g_pw = &pm;
        syle_machine_poweroff_ops po{};
        po.ctx = &pm; po.persistent_storage = true;
        po.output_mode = [](unsigned m) { assert(m == 0u); ++g_pw->out_calls; };
        po.log = [](const char *) { ++g_pw->log_calls; };
        po.log_pci_pt_status = []() { ++g_pw->pt_status; };
        po.flush_backing = [](void *c) -> bool { auto &m = *static_cast<pw_mock *>(c); ++m.flush_calls; return !m.fail_flush; };
        po.quiesce_restart = []() -> bool { ++g_pw->quiesce_calls; return !g_pw->fail_quiesce; };
        po.log_checkpoint = []() { ++g_pw->ckpt_calls; };
        po.pci_pt_shutdown = []() -> bool { ++g_pw->pt_shut; return !g_pw->fail_shut; };
        po.is_kvm_env = []() -> bool { return g_pw->is_kvm; };
        po.reboot_cf9 = []() { ++g_pw->cf9_calls; };
        /* Missing persistent callback fails closed with zero side effects. */
        {
            auto bad = po; bad.pci_pt_shutdown = nullptr;
            assert(!syle_machine_platform_poweroff(&bad) && pm.out_calls == 0u && pm.log_calls == 0u);
        }
        /* Bare-metal success flushes, quiesces, checkpoints, shuts down PT, and calls CF9. */
        assert(!syle_machine_platform_poweroff(&po));
        assert(pm.out_calls == 1u && pm.pt_status == 1u && pm.flush_calls == 1u &&
               pm.quiesce_calls == 1u && pm.ckpt_calls == 1u && pm.pt_shut == 1u && pm.cf9_calls == 1u);
        /* KVM environment skips CF9 reboot. */
        pm = {}; pm.is_kvm = true;
        assert(!syle_machine_platform_poweroff(&po) && pm.pt_shut == 1u && pm.cf9_calls == 0u);
        /* Flush failure stops before quiesce/checkpoint/CF9. */
        pm = {}; pm.fail_flush = true;
        assert(!syle_machine_platform_poweroff(&po) && pm.flush_calls == 1u && pm.quiesce_calls == 0u && pm.cf9_calls == 0u);
    }
    std::puts("Machine scope: capability menu, CREATE/STOP, S5 warm release/create and failed detach PASS");
    return 0;
}
