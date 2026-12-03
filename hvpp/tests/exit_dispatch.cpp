#include "../vm/exit_dispatch.hpp"

#include <cassert>
#include <cstdio>

#include "../vm/vm.hpp"

namespace {
    struct dispatch_fixture {
            syle::exit_dispatcher *dispatcher{};
            unsigned io_hits{}, mmio_hits{}, cpuid_hits{}, pause_hits{}, fallback_hits{};
            bool reenter{};
            vm_exit_action next_action{VM_EXIT_CONTINUE};
    };

    vm_exit_action on_io(void *raw, const vm_exit_info *info) {
        auto &f = *static_cast<dispatch_fixture *>(raw);
        assert((info->reason & 0xffffu) == SYLE_EXIT_IO_INSN);
        ++f.io_hits;
        if (f.reenter) {
            auto nested = *info;
            nested.cpu_id = info->cpu_id + 1;  // Different logical CPU on the same physical executor.
            assert(f.dispatcher->dispatch(nested) == VM_EXIT_FAULT);
        }
        return f.next_action;
    }

    vm_exit_action on_mmio(void *raw, const vm_exit_info *info) {
        auto &f = *static_cast<dispatch_fixture *>(raw);
        assert(info->guest_gpa == 0xfed00000ULL);
        ++f.mmio_hits;
        return VM_EXIT_CONTINUE;
    }

    vm_exit_action on_cpuid(void *raw, const vm_exit_info *) {
        ++static_cast<dispatch_fixture *>(raw)->cpuid_hits;
        return VM_EXIT_CONTINUE;
    }

    vm_exit_action on_pause(void *raw, const vm_exit_info *) {
        ++static_cast<dispatch_fixture *>(raw)->pause_hits;
        return VM_EXIT_PAUSE_BACKOFF;
    }

    vm_exit_action on_fallback(void *raw, const vm_exit_info *info) {
        auto &f = *static_cast<dispatch_fixture *>(raw);
        assert((info->reason & 0xffffu) == SYLE_EXIT_XSETBV);
        ++f.fallback_hits;
        return VM_EXIT_POWER_OFF;
    }

    void test_instruction_slots() {
        struct slot {
                vm_exit_handler_fn vm_exit_handlers::*member;
                uint32_t reason;
        };

        const slot slots[] = {
            {&vm_exit_handlers::on_monitor_trap, 37},    {&vm_exit_handlers::on_tpr_threshold, 43},
            {&vm_exit_handlers::on_invlpg, 14},          {&vm_exit_handlers::on_rdpmc, 15},
            {&vm_exit_handlers::on_rdtsc, 16},           {&vm_exit_handlers::on_dr_access, 29},
            {&vm_exit_handlers::on_wbinvd, 54},          {&vm_exit_handlers::on_xsetbv, 55},
            {&vm_exit_handlers::on_vmx_instruction, 19}, {&vm_exit_handlers::on_vmx_instruction, 20},
            {&vm_exit_handlers::on_vmx_instruction, 21}, {&vm_exit_handlers::on_vmx_instruction, 22},
            {&vm_exit_handlers::on_vmx_instruction, 23}, {&vm_exit_handlers::on_vmx_instruction, 24},
            {&vm_exit_handlers::on_vmx_instruction, 25}, {&vm_exit_handlers::on_vmx_instruction, 26},
            {&vm_exit_handlers::on_vmx_instruction, 27}, {&vm_exit_handlers::on_vmx_instruction, 50},
            {&vm_exit_handlers::on_vmx_instruction, 53},
        };
        for (const auto &s : slots) {
            syle::exit_dispatcher dispatcher;
            uint32_t reason = s.reason;
            vm_exit_handlers handlers{};
            handlers.ctx = &reason;
            handlers.*s.member = [](void *raw, const vm_exit_info *info) {
                assert(info->reason == *static_cast<uint32_t *>(raw));
                return VM_EXIT_CONTINUE;
            };
            assert(dispatcher.bind(handlers) && dispatcher.bind(handlers));
            auto changed = handlers;
            changed.*s.member = nullptr;
            assert(!dispatcher.bind(changed));
            vm_exit_info info{};
            info.reason = reason;
            assert(dispatcher.dispatch(info) == VM_EXIT_CONTINUE);
            info.reason = 999;
            assert(dispatcher.dispatch(info) == VM_EXIT_UNHANDLED);
        }
    }

    void test_dispatch_routing_and_step_integration() {
        syle::exit_dispatcher d;
        dispatch_fixture f{&d};
        vm_exit_handlers h{};
        h.ctx = &f;
        h.on_io = on_io;
        h.on_mmio = on_mmio;
        h.on_cpuid = on_cpuid;
        h.on_pause = on_pause;
        h.on_fallback = on_fallback;

        assert(d.bind(h));
        assert(d.bind(h));  // Same resident plan survives a backend warm restart.
        auto changed = h;
        changed.ctx = nullptr;
        assert(!d.bind(changed));

        // Basic reason masking (upper VMX flags ignored)
        assert(d.dispatch({0, SYLE_EXIT_IO_INSN | (1u << 31), 0, 0x1000, 2, 0, 0, 0x202, 0, 0, 0, 0, 0}) ==
               VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_EPT_VIOLATION, 1, 0x1002, 4, 0xfed00000ULL, 0, 0x202, 0, 0, 0, 0, 0}) ==
               VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_CPUID, 0, 0x1006, 2, 0, 0, 0x202, 0, 0, 0, 0, 0}) == VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_XSETBV, 0, 0x1008, 3, 0, 0, 0x202, 0, 0, 0, 0, 0}) == VM_EXIT_POWER_OFF);
        assert(f.io_hits == 1 && f.mmio_hits == 1 && f.cpuid_hits == 1 && f.fallback_hits == 1);

        // Integration with vm::step() + vm_scheduler using PAUSE backoff
        syle::vm machine;
        assert(machine.create_devices());

        struct step_ctx {
                syle::exit_dispatcher *d;
                uint32_t order[4]{};
                unsigned count{};
        } sc{&d};

        auto is_runnable = [](void *, uint32_t id) noexcept {
            return id < 2;
        };
        auto run_slice = [](void *raw, uint32_t cpu_id) noexcept {
            auto &s = *static_cast<step_ctx *>(raw);
            s.order[s.count++] = cpu_id;
            const uint32_t reason = (s.count == 1 && cpu_id == 0) ? SYLE_EXIT_PAUSE : SYLE_EXIT_CPUID;
            return syle::exit_dispatcher::to_slice_outcome(
                s.d->dispatch({cpu_id, reason, 0, 0, 2, 0, 0, 0x202, 0, 0, 0, 0, 0}));
        };
        const auto res = machine.step(3, 2, is_runnable, run_slice, &sc);
        assert(res.outcome == VM_ROUND_YIELD && res.consumed == 3);
        assert(sc.order[0] == 0 && sc.order[1] == 1 && sc.order[2] == 1);
        assert(f.pause_hits == 1 && f.cpuid_hits == 3);
        assert(machine.unbind_devices());
    }

    void test_direct_dispatch_retention() {
        syle::vm machine;

        struct fixture {
                syle::vm *machine;
                unsigned calls{};
        } f{&machine};

        vm_exit_handlers handlers{};
        handlers.ctx = &f;
        handlers.on_hlt = [](void *raw, const vm_exit_info *info) {
            auto &f = *static_cast<fixture *>(raw);
            ++f.calls;
            auto *devices = f.machine->devices();
            assert(devices);
            assert(!f.machine->unbind_devices());
            assert(f.machine->devices() == devices);
            assert(f.machine->dispatch_exit(*info) == VM_EXIT_FAULT);
            return VM_EXIT_YIELD;
        };
        assert(machine.bind_exit_handlers(handlers));
        vm_exit_info info{};
        info.reason = SYLE_EXIT_HLT;
        assert(machine.dispatch_exit(info) == VM_EXIT_FAULT && !f.calls);
        assert(machine.create_devices());
        assert(machine.dispatch_exit(info) == VM_EXIT_YIELD && f.calls == 1);
        assert(machine.dispatch_exit(info) == VM_EXIT_FAULT && f.calls == 1);
        assert(machine.unbind_devices() && !machine.devices());
    }

    void test_forward_yield() {
        syle::vm machine;
        assert(machine.create_devices());
        unsigned calls = 0;
        vm_exit_handlers handlers{};
        handlers.on_hlt = [](void *, const vm_exit_info *) {
            return VM_EXIT_YIELD;
        };
        assert(machine.bind_exit_handlers(handlers));
        auto runnable = [](void *, uint32_t) noexcept {
            return true;
        };
        auto run_slice = [](void *ctx, uint32_t) noexcept {
            ++*static_cast<unsigned *>(ctx);
            return syle::slice_outcome::yielded;
        };
        assert(machine.step(8, 1, nullptr, run_slice, &calls).outcome == VM_ROUND_FAILED);
        assert(calls == 0);
        const auto result = machine.step(8, 1, runnable, run_slice, &calls);
        assert(result.outcome == VM_ROUND_YIELD && result.consumed == 1 && calls == 1);
        assert(machine.unbind_devices());
    }

    void test_unhandled_and_reentry_sticky_fault() {
        vm_exit_handlers minimal{};
        assert(syle_vm_dispatch_exit(&minimal, nullptr) == VM_EXIT_FAULT);
        const vm_exit_info hlt{0, SYLE_EXIT_HLT, 0, 0x2000, 1, 0, 0, 0x202, 0, 0, 0, 0, 0};
        assert(syle_vm_dispatch_exit(&minimal, &hlt) == VM_EXIT_UNHANDLED);

        syle::exit_dispatcher d;
        dispatch_fixture f{&d};
        f.reenter = true;
        vm_exit_handlers h{};
        h.ctx = &f;
        h.on_io = on_io;
        assert(d.bind(h));
        const vm_exit_info io{0, SYLE_EXIT_IO_INSN, 0, 0x1000, 2, 0, 0, 0x202, 0, 0, 0, 0, 0};
        assert(d.dispatch(io) == VM_EXIT_FAULT && d.failed());
        assert(d.dispatch(io) == VM_EXIT_FAULT);  // sticky fault
    }
}  // namespace

int main() {
    test_instruction_slots();
    test_dispatch_routing_and_step_integration();
    test_forward_yield();
    test_direct_dispatch_retention();
    test_unhandled_and_reentry_sticky_fault();
    std::puts("P3-4: exit_dispatcher routing, vm::step PAUSE integration and sticky fault PASS");
    return 0;
}
