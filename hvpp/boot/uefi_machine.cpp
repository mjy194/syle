#include "uefi_machine.hpp"

namespace syle::boot {

    bool uefi_machine::configure(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                 const uefi_machine_ops &ops) noexcept {
        if (_phase != machine_phase::idle || _tx.is_busy() || _tx.is_failed() || !ops.run_round)
            return false;
        if (!_hv.bind_backend(&backend))
            return false;
        if (!_dispatcher.bind(handlers, &backend))
            return false;

        vm_devices::irq_sink sink{};
        sink.ctx = this;
        sink.raise_irq = [](void *raw, uint32_t gsi, bool level) noexcept {
            if (level && gsi < 240u)
                (void)static_cast<uefi_machine *>(raw)->_bsp_irq.raise_vector(0u, static_cast<uint8_t>(0x20u + gsi));
        };
        sink.request_reset = [](void *raw) noexcept { static_cast<uefi_machine *>(raw)->_reset_latched = true; };
        sink.request_poweroff = [](void *raw) noexcept {
            static_cast<uefi_machine *>(raw)->_poweroff_latched = true;
        };
        if (!_chipset.bind(sink))
            return false;

        _ops = ops;
        _reset_latched = false;
        _poweroff_latched = false;
        _phase = machine_phase::configured;
        return true;
    }

    bool uefi_machine::start() noexcept {
        if (_phase != machine_phase::configured || _tx.is_busy() || _tx.is_failed())
            return false;
        _phase = machine_phase::running;
        return true;
    }

    slice_outcome uefi_machine::step_round(uint32_t owner_cpu) noexcept {
        if (_phase != machine_phase::running || _tx.is_failed())
            return slice_outcome::faulted;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted()) {
            _phase = machine_phase::faulted;
            return slice_outcome::faulted;
        }
        slice_outcome out = slice_outcome::faulted;
        if (!_ops.run_round(_ops.ctx, out)) {
            _phase = machine_phase::faulted;
            return slice_outcome::faulted;
        }
        if (_poweroff_latched || out == slice_outcome::powered_off) {
            _phase = machine_phase::powered_off;
            guard.commit();
            return slice_outcome::powered_off;
        }
        if (_reset_latched || out == slice_outcome::reset_requested) {
            _phase = machine_phase::reset_requested;
            guard.commit();
            return slice_outcome::reset_requested;
        }
        if (out == slice_outcome::faulted) {
            _phase = machine_phase::faulted;
            return slice_outcome::faulted;
        }
        guard.commit();
        return out;
    }

    bool uefi_machine::quiesce() noexcept {
        if (_tx.is_busy()) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        if (_ops.quiesce_all && !_ops.quiesce_all(_ops.ctx)) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        _phase = machine_phase::quiesced;
        return true;
    }

    bool uefi_machine::shutdown() noexcept {
        if (!quiesce())
            return false;
        if (_ops.flush_storage && !_ops.flush_storage(_ops.ctx)) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        _phase = machine_phase::powered_off;
        return true;
    }

    bool uefi_machine::reap() noexcept {
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        if (_ops.release_all && !_ops.release_all(_ops.ctx)) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        _dispatcher.reset();
        _chipset.reset();
        _bsp_irq.reset();
        _ops = {};
        _reset_latched = false;
        _poweroff_latched = false;
        _tx.reset();
        _phase = machine_phase::idle;
        return true;
    }

}  // namespace syle::boot
