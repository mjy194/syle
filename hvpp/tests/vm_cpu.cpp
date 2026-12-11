#include <cassert>
#include <cstdio>

#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/cpu_native.h"
#include "../vm/vm_cpu_legacy.h"
#include "../vmm.hpp"

extern "C" {
#include "../vm/vcpu/guest_apic.h"
}

namespace {
    struct hw_image {
            uint64_t sel{}, base{}, rip{};
            unsigned writes{};
    };

    struct machine {
            hw_image arch{};
            unsigned starts{}, stops{}, begins{}, rounds{}, pios{}, mmios{}, halts{};
            bool fail_stop{};
    };

    bool read_arch(void *ctx, uint32_t field, uint64_t *value) {
        const auto &r = *static_cast<hw_image *>(ctx);
        switch (field) {
            case 0x0802: *value = r.sel; return true;
            case 0x6808: *value = r.base; return true;
            case 0x681e: *value = r.rip; return true;
            default: return false;
        }
    }

    bool write_arch(void *ctx, uint32_t field, uint64_t value) {
        auto &r = *static_cast<hw_image *>(ctx);
        ++r.writes;
        switch (field) {
            case 0x0802: r.sel = value; return true;
            case 0x6808: r.base = value; return true;
            case 0x681e: r.rip = value; return true;
            default: return false;
        }
    }

    uint64_t identity(void *) { return 42; }

    int prepare(void *, uint64_t) { return 0; }
    int start(void *ctx) { ++static_cast<machine *>(ctx)->starts; return 0; }
    int stop(void *ctx) {
        auto &state = *static_cast<machine *>(ctx);
        ++state.stops;
        return state.fail_stop ? 1 : 0;
    }
    int release(void *) { return 0; }
    const guest_backend backend{prepare, start, stop, release, nullptr, nullptr, nullptr};

    bool begin(void *ctx) {
        ++static_cast<machine *>(ctx)->begins;
        return true;
    }
    vm_round_outcome round(void *ctx, uint64_t budget, uint64_t *used) {
        assert(budget == 8);
        ++static_cast<machine *>(ctx)->rounds;
        *used = 3;
        return VM_ROUND_CONTINUE;
    }
    vm_exit_action pio(void *ctx, const vm_exit_info *e) {
        assert((e->qualification >> 16) == 0x70);
        ++static_cast<machine *>(ctx)->pios;
        return VM_EXIT_CONTINUE;
    }
    vm_exit_action mmio(void *ctx, const vm_exit_info *e) {
        assert(e->guest_gpa == 0xfed00000);
        ++static_cast<machine *>(ctx)->mmios;
        return VM_EXIT_CONTINUE;
    }
    vm_exit_action halt(void *ctx, const vm_exit_info *) {
        ++static_cast<machine *>(ctx)->halts;
        return VM_EXIT_CONTINUE;
    }
    vm_exit_action park(void *, const vm_exit_info *) { return VM_EXIT_PAUSE_BACKOFF; }
    vm_exit_action power(void *, const vm_exit_info *) { return VM_EXIT_POWER_OFF; }

    lvs_result execute(void *, lvs_state *, const lvs_ops *) { return LVS_EXIT; }
    lvs_state banks[3];

    void run_tests() {
        machine m{};
        syle::vmm root;
        assert(root.initialize(1, &backend, &m, nullptr, nullptr) && root.enable() == 0);
        const auto handle = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0 && root.create_devices());
        const auto runtime = root.active_handle();
        auto &vm = *static_cast<syle::vm *>(runtime.owner);
        assert(&vm.dev_bus() == &vm.dev_bus() && !vm.running() && !vm.run_round() && !vm.stop());
        const vm_run_ops ops{&m, begin, {round}, 0};
        assert(root.bind_execution(ops, 8));
        for (unsigned i = 0; i < 3; ++i)
            assert(lvs_init(&banks[i]) && root.bind_cpu(i, &banks[i]));
        auto &bsp = *root.cpu(0);
        auto &ap = *root.cpu(1);
        auto &peer = *root.cpu(2);
        assert(!bsp.init(1, syle::cpu_role::bsp) && !bsp.init(0, syle::cpu_role::ap));
        assert(bsp.init(0, syle::cpu_role::bsp) && ap.init(1, syle::cpu_role::ap));
        assert(bsp.role() == syle::cpu_role::bsp && ap.role() == syle::cpu_role::ap);
        assert(!bsp.halted() && bsp.prep_entry() && !bsp.rst_init() && !bsp.sipi(7));
        assert(ap.halted() && !ap.prep_entry());
        assert(ap.sipi(7) && !ap.halted() && !ap.prep_entry());  // no selected architecture
        assert(ap.rst_init() && ap.halted());
        lvn_context native{};
        native.enabled = true;
        fbd_bank debug{};
        vcpu_gp_event gp{};
        vcpu_debug_pf pf{};
        struct vcpu_event_commit event{};
        cpu_control_state controls{};
        assert(ap.bind_state({&native, &debug, &gp, &pf, &event}));
        const cpu_arch_backend binding{{&m.arch, read_arch, write_arch}, identity, {}, &controls};
        assert(ap.bind_architecture(binding));
        assert(ap.sipi(0x9a) && ap.sipi(0x42) && !ap.halted() && ap.prep_entry());
        assert(ap.rst_init() && ap.halted() && !ap.prep_entry() && !ap.state()->pending());
        assert(vm.send_ipi(0, {1, 0x9a, 6, false}) && !ap.state()->pending());
        assert(ap.prep_entry());
        assert(ap.sipi(0x42));  // ignored; first accepted vector wins.
        uint64_t value{};
        assert(ap.state()->read(CPU_CS_SELECTOR, value) && value == 0x9a00);
        assert(ap.state()->read(CPU_CS_BASE, value) && value == 0x9a000);
        assert(ap.state()->read(CPU_RIP, value) && value == 0);
        const lvs_ops raw{};
        assert(ap.run(&raw, execute) == LVS_EXIT && m.arch.writes == 3 && m.arch.sel == 0x9a00 &&
               m.arch.base == 0x9a000 && !m.arch.rip);

        guest_apic lapics[3]{};
        assert(syle_vcpu_bind_lapic(&banks[0], &lapics[0]) && syle_vcpu_bind_lapic(&banks[1], &lapics[1]));
        assert(bsp.configure_interrupts(0, false, true) && ap.configure_interrupts(0, false, true));
        assert(!vm.send_ipi(0, {3, 0x40, 0, false}) && !vm.send_ipi(0, {0, 0x40, 0, true}));
        uint8_t vector{};
        assert(!ap.poll_pending_irq(&vector));  // all targets preflight before broadcast
        assert(syle_vcpu_bind_lapic(&banks[2], &lapics[2]) && peer.configure_interrupts(0, false, true));
        assert(vm.send_ipi(0, {0, 0x40, 0, true}) && !bsp.poll_pending_irq(&vector));
        assert(ap.poll_pending_irq(&vector) && vector == 0x40 && ap.acknowledge_irq(vector));
        assert(peer.poll_pending_irq(&vector) && vector == 0x40);
        assert(!syle_vm_ctx_send_ipi({runtime.owner, runtime.generation + 1}, 1, 0, 0x41, 0));
        assert(syle_vm_ctx_send_ipi(runtime, 1, 0, 0x41, 0));
        assert(bsp.poll_pending_irq(&vector) && vector == 0x41);

        vm_exit_handlers routes{};
        routes.ctx = &m;
        routes.on_io = pio;
        routes.on_mmio = mmio;
        routes.on_hlt = halt;
        routes.on_pause = park;
        routes.on_fallback = power;
        assert(root.bind_exit_handlers(routes));
        vm_exit_info e{};
        e.valid = CPU_EXIT_BASIC;
        e.reason = SYLE_EXIT_IO_INSN;
        e.qualification = 0x700008;
        assert(bsp.on_exit(e, vm.dev_bus()) == syle::exit_act::cont && m.pios == 1);
        e.cpu_id = 1;
        assert(bsp.on_exit(e, vm.dev_bus()) == syle::exit_act::fault && m.pios == 1);
        assert(syle_vm_ctx_dispatch_cpu_exit(runtime, &e) == VM_EXIT_CONTINUE && m.pios == 2);
        e.reason = SYLE_EXIT_EPT_VIOLATION;
        e.guest_gpa = 0xfed00000;
        assert(ap.on_exit(e, vm.dev_bus()) == syle::exit_act::cont && m.mmios == 1);
        e.reason = SYLE_EXIT_PAUSE;
        assert(ap.on_exit(e, vm.dev_bus()) == syle::exit_act::cont);
        e.reason = SYLE_EXIT_HLT;
        assert(ap.on_exit(e, vm.dev_bus()) == syle::exit_act::halt && m.halts == 1 && ap.halted() && !ap.prep_entry());
        assert(vm.send_ipi(0, {1, 2, 4, false}) && ap.prep_entry() && !ap.halted());
        e.reason = SYLE_EXIT_VMCALL;
        assert(ap.on_exit(e, vm.dev_bus()) == syle::exit_act::stop);
        assert(vm.send_ipi(0, {1, 0, 5, false}) && ap.halted() && !ap.prep_entry());
        assert(vm.send_ipi(0, {1, 0x08, 6, false}) && ap.prep_entry());

        assert(root.call(1, SYLE_GUEST_START, handle, 0) == 0 && vm.running());
        assert(vm.run_round() && m.begins == 1 && m.rounds == 1);
        assert(vm.run_round() && m.begins == 2 && m.rounds == 2);
        assert(vm.stop() && vm.stop() && !vm.running() && !vm.run_round() && m.stops == 1);
        assert(root.call(1, SYLE_GUEST_START, handle, 0) == 0 && vm.running());
        bsp.tick_timer(10);
        assert(lapics[0].timer.last_now == 10 && bsp.prep_entry());
        bsp.tick_timer(9);  // monotonicity failure cannot be cleared by a later success.
        bsp.tick_timer(11);
        assert(lapics[0].timer.last_now == 10 && !bsp.prep_entry());

        m.fail_stop = true;
        assert(!vm.stop() && !vm.running());
        m.fail_stop = false;
        for (unsigned i = 0; i < 3; ++i)
            assert(root.close_cpu(i, &banks[i]));
        assert(root.shutdown() == 0);
    }
}

int main() {
    run_tests();
    std::puts("vm/cpu: BSP/AP INIT/SIPI, staged startup, device exits, IPI, HLT, timer, one round and stop PASS");
    return 0;
}
