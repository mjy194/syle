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
            assert(f.dispatcher->dispatch(*info) == VM_EXIT_FAULT);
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
        assert(!d.bind(h));  // double-bind rejected

        // Basic reason masking (upper VMX flags ignored)
        assert(d.dispatch({0, SYLE_EXIT_IO_INSN | (1u << 31), 0, 0x1000, 2, 0, 0, 0x202}) == VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_EPT_VIOLATION, 1, 0x1002, 4, 0xfed00000ULL, 0, 0x202}) == VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_CPUID, 0, 0x1006, 2, 0, 0, 0x202}) == VM_EXIT_CONTINUE);
        assert(d.dispatch({0, SYLE_EXIT_XSETBV, 0, 0x1008, 3, 0, 0, 0x202}) == VM_EXIT_POWER_OFF);
        assert(f.io_hits == 1 && f.mmio_hits == 1 && f.cpuid_hits == 1 && f.fallback_hits == 1);

        // Integration with vm::step() + vm_scheduler using PAUSE backoff
        syle::vm machine;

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
            return syle::exit_dispatcher::to_slice_outcome(s.d->dispatch({cpu_id, reason, 0, 0, 2, 0, 0, 0x202}));
        };
        const auto res = machine.step(3, 2, is_runnable, run_slice, &sc);
        assert(res.outcome == VM_ROUND_YIELD && res.consumed == 3);
        assert(sc.order[0] == 0 && sc.order[1] == 1 && sc.order[2] == 1);
        assert(f.pause_hits == 1 && f.cpuid_hits == 3);
    }

    void test_unhandled_and_reentry_sticky_fault() {
        vm_exit_handlers minimal{};
        assert(syle_vm_dispatch_exit(&minimal, nullptr) == VM_EXIT_FAULT);
        const vm_exit_info hlt{0, SYLE_EXIT_HLT, 0, 0x2000, 1, 0, 0, 0x202};
        assert(syle_vm_dispatch_exit(&minimal, &hlt) == VM_EXIT_UNHANDLED);

        syle::exit_dispatcher d;
        dispatch_fixture f{&d};
        f.reenter = true;
        vm_exit_handlers h{};
        h.ctx = &f;
        h.on_io = on_io;
        assert(d.bind(h));
        const vm_exit_info io{0, SYLE_EXIT_IO_INSN, 0, 0x1000, 2, 0, 0, 0x202};
        assert(d.dispatch(io) == VM_EXIT_FAULT && d.failed());
        assert(d.dispatch(io) == VM_EXIT_FAULT);  // sticky fault
    }
}  // namespace

int main() {
    test_dispatch_routing_and_step_integration();
    test_unhandled_and_reentry_sticky_fault();
    std::puts("P3-4: exit_dispatcher routing, vm::step PAUSE integration and sticky fault PASS");
    return 0;
}
