#include "vcpu.hpp"

#include "../bus.hpp"
#include "../exit_dispatch.hpp"

extern "C" {
#include "guest_apic.h"
}

namespace syle {

    struct bus::exit_request {
            const vm_exit_info &info;
            vm_exit_action action{VM_EXIT_FAULT};
    };

    void bus::retire_device_exit(exit_request &req) noexcept {
        // Qualification is not a decoded operand. The existing CPU/device
        // adapter validates bounds and retires architectural state first.
        if (_exit_dispatch)
            req.action = _exit_dispatch->dispatch(req.info);
    }

    bool vcpu::init(uint32_t id, cpu_role role) noexcept {
        if (id != _id || role != _role || load_state() != exec_state::idle || !interrupt_accessible())
            return false;
        if (_logical_startup)
            return true;
        _logical_startup = true;
        _wait_sipi = role == cpu_role::ap;
        return true;
    }

    bool vcpu::rst_init() noexcept {
        if (_role != cpu_role::ap || !interrupt_accessible() || !_logical_startup || _timer_failed)
            return false;
        _wait_sipi = true;
        _halted = _halt_if = _startup_pending = false;
        if (_startup_staged) {
            _state.cancel_sipi();
            _startup_staged = false;
        }
        return true;
    }

    bool vcpu::sipi(uint8_t vec) noexcept {
        if (_role != cpu_role::ap || !_logical_startup || !interrupt_accessible() || _timer_failed)
            return false;
        // Repeated SIPIs after the first accepted launch do not restart an AP.
        if (!_wait_sipi)
            return true;
        // IPI delivery may run with the sender's VMCS selected. Queue the
        // vector; only the owner selecting this AP may stage its registers.
        _startup_vec = vec;
        _startup_pending = true;
        _wait_sipi = false;
        return true;
    }

    bool vcpu::prep_entry() noexcept {
        if (load_state() != exec_state::idle)
            return false;
        if (_halted && _logical_startup && _apic) {
            uint8_t vector{};
            if (_apic->nmi_pending || (_halt_if && guest_apic_select(_apic, &vector)))
                _halted = false;
        }
        return entry_ready() && stage_startup();
    }

    vm_exit_action vcpu::dispatch(const vm_exit_info &ex, bus &b, bool *halt_exit) noexcept {
        if (halt_exit)
            *halt_exit = false;
        const auto state = load_state();
        if (state != exec_state::idle || !_bank || _bank->host_dirty || _timer_failed ||
            ex.cpu_id != _id || !(ex.valid & CPU_EXIT_BASIC) || (ex.reason & (1u << 31)) || !b._exit_dispatch)
            return VM_EXIT_FAULT;

        const auto reason = ex.reason & 0xffffu;
        const auto *backend = b._exit_dispatch->backend();
        const auto kind = backend && backend->classify_exit ? backend->classify_exit(ex.reason) : SYLE_HV_EXIT_UNKNOWN;
        const bool device_exit = backend && backend->classify_exit
                                     ? kind == SYLE_HV_EXIT_IO || kind == SYLE_HV_EXIT_STAGE2_FAULT
                                     : reason == SYLE_EXIT_IO_INSN || reason == SYLE_EXIT_EPT_VIOLATION;
        if (device_exit) {
            bus::exit_request req{ex};
            b.retire_device_exit(req);
            return req.action;
        }

        const auto action = b._exit_dispatch->dispatch(ex);
        if (action == VM_EXIT_CONTINUE && (backend && backend->classify_exit ? kind == SYLE_HV_EXIT_HLT
                                                                           : reason == SYLE_EXIT_HLT)) {
            if (halt_exit)
                *halt_exit = true;
            _halted = true;
            _halt_if = (ex.guest_rflags & 0x200u) != 0;
        }
        return action;
    }

    exit_act vcpu::on_exit(const vm_exit_info &ex, bus &b) noexcept {
        bool halt_exit;
        switch (dispatch(ex, b, &halt_exit)) {
            case VM_EXIT_CONTINUE: return halt_exit ? exit_act::halt : exit_act::cont;
            case VM_EXIT_PAUSE_BACKOFF:
            case VM_EXIT_YIELD: return exit_act::cont;
            case VM_EXIT_POWER_OFF:
            case VM_EXIT_RESET: return exit_act::stop;
            default: return exit_act::fault;
        }
    }

    void vcpu::tick_timer(uint64_t now) noexcept {
        if (_apic && !_timer_failed && interrupt_accessible() && !service_interrupt_timer(now))
            _timer_failed = true;
    }

    bool vcpu::can_ipi(uint8_t mode, uint8_t vec) const noexcept {
        if (!interrupt_accessible() || _timer_failed)
            return false;
        if (mode == 5 || mode == 6)
            return _logical_startup && _role == cpu_role::ap && (mode != 5 || !vec);
        if (!_apic)
            return false;
        if (mode == 4)
            return true;
        if (mode != 0 || vec < 16)
            return false;
        auto next = *_apic;
        return vec < 32 ? lapic_enqueue_fixed(&next.irq, vec) : guest_apic_enqueue(&next, vec, false);
    }

    bool vcpu::receive_ipi(uint8_t mode, uint8_t vec) noexcept {
        if (!can_ipi(mode, vec))
            return false;
        switch (mode) {
            case 0:
                return vec < 32 ? lapic_enqueue_fixed(&_apic->irq, vec) : guest_apic_enqueue(_apic, vec, false);
            case 4:
                _apic->nmi_pending = true;
                return true;
            case 5: return rst_init();
            case 6: return sipi(vec);
            default: return false;
        }
    }

}  // namespace syle
