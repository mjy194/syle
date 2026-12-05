#include "uefi_machine.hpp"
#include "uefi_machine.h"

#include <new>
#include "../hv/vmx/vmx_backend.hpp"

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
        if ((_phase != machine_phase::configured && _phase != machine_phase::quiesced) || _tx.is_busy() ||
            _tx.is_failed())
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

namespace {

    struct c_bridge_state {
            void *ctx{};
            bool (*run_round)(void *, int *){};
            bool (*quiesce_all)(void *){};
            bool (*flush_storage)(void *){};
            bool (*release_all)(void *){};
    };

    using syle::boot::uefi_machine;
    alignas(uefi_machine) constinit unsigned char uefi_machine_storage[sizeof(uefi_machine)]{};
    constinit uefi_machine *g_uefi_machine{};
    constinit c_bridge_state g_c_bridge{};

    bool bridge_run_round(void *raw, syle::slice_outcome &out) noexcept {
        auto *st = static_cast<c_bridge_state *>(raw);
        if (!st || !st->run_round)
            return false;
        int code = SYLE_UEFI_STEP_FAULTED;
        if (!st->run_round(st->ctx, &code))
            return false;
        switch (code) {
            case SYLE_UEFI_STEP_CONTINUE: out = syle::slice_outcome::continue_run; return true;
            case SYLE_UEFI_STEP_PAUSE_SPIN: out = syle::slice_outcome::pause_spin; return true;
            case SYLE_UEFI_STEP_POWERED_OFF: out = syle::slice_outcome::powered_off; return true;
            case SYLE_UEFI_STEP_RESET_REQUESTED: out = syle::slice_outcome::reset_requested; return true;
            case SYLE_UEFI_STEP_YIELDED: out = syle::slice_outcome::yielded; return true;
            default: out = syle::slice_outcome::faulted; return true;
        }
    }

    bool bridge_quiesce(void *raw) noexcept {
        auto *st = static_cast<c_bridge_state *>(raw);
        return !st || !st->quiesce_all || st->quiesce_all(st->ctx);
    }

    bool bridge_flush(void *raw) noexcept {
        auto *st = static_cast<c_bridge_state *>(raw);
        return !st || !st->flush_storage || st->flush_storage(st->ctx);
    }

    bool bridge_release(void *raw) noexcept {
        auto *st = static_cast<c_bridge_state *>(raw);
        return !st || !st->release_all || st->release_all(st->ctx);
    }

}  // namespace

extern "C" {

bool syle_uefi_machine_configure(void *ctx, bool (*run_round)(void *ctx, int *out_status),
                                 bool (*quiesce_all)(void *ctx), bool (*flush_storage)(void *ctx),
                                 bool (*release_all)(void *ctx)) {
    if (!run_round)
        return false;
    if (!syle_uefi_machine_reap())
        return false;
    g_uefi_machine = ::new (uefi_machine_storage) uefi_machine();
    g_c_bridge = c_bridge_state{ctx, run_round, quiesce_all, flush_storage, release_all};
    const vm_exit_handlers empty_handlers{};
    const syle::boot::uefi_machine_ops ops{
        &g_c_bridge, bridge_run_round, bridge_quiesce, bridge_flush, bridge_release,
    };
    if (g_uefi_machine->configure(syle::vmx_backend_ops(), empty_handlers, ops))
        return true;
    // Failed configure has not installed the callbacks or acquired resources.
    g_uefi_machine->~uefi_machine();
    g_uefi_machine = nullptr;
    g_c_bridge = {};
    return false;
}

bool syle_uefi_machine_start(void) {
    return g_uefi_machine && g_uefi_machine->start();
}

int syle_uefi_machine_step(uint32_t owner_cpu) {
    if (!g_uefi_machine)
        return SYLE_UEFI_STEP_FAULTED;
    switch (g_uefi_machine->step_round(owner_cpu)) {
        case syle::slice_outcome::continue_run: return SYLE_UEFI_STEP_CONTINUE;
        case syle::slice_outcome::pause_spin: return SYLE_UEFI_STEP_PAUSE_SPIN;
        case syle::slice_outcome::powered_off: return SYLE_UEFI_STEP_POWERED_OFF;
        case syle::slice_outcome::reset_requested: return SYLE_UEFI_STEP_RESET_REQUESTED;
        case syle::slice_outcome::yielded: return SYLE_UEFI_STEP_YIELDED;
        default: return SYLE_UEFI_STEP_FAULTED;
    }
}

bool syle_uefi_machine_quiesce(void) {
    return !g_uefi_machine || g_uefi_machine->quiesce();
}

bool syle_uefi_machine_shutdown(void) {
    return !g_uefi_machine || g_uefi_machine->shutdown();
}

bool syle_uefi_machine_reap(void) {
    if (!g_uefi_machine)
        return true;
    if (!g_uefi_machine->reap())
        return false;
    g_uefi_machine->~uefi_machine();
    g_uefi_machine = nullptr;
    g_c_bridge = {};
    return true;
}

}  // extern "C"
