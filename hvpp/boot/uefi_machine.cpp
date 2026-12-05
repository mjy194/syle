#include "uefi_machine.hpp"

#include <new>

#include "../hv/vmx/vmx_backend.hpp"

namespace {
    constexpr syle_uefi_machine_config default_machine_config{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u,
                                                               false, false, false};
}

namespace syle::boot {

    bool uefi_machine::configure(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                 const uefi_machine_ops &ops) noexcept {
        return configure(default_machine_config, backend, handlers, ops);
    }

    bool uefi_machine::configure(const syle_uefi_machine_config &cfg, const hv_backend_ops &backend,
                                 const vm_exit_handlers &handlers, const uefi_machine_ops &ops) noexcept {
        if (_phase != machine_phase::idle || _tx.is_busy() || _tx.is_failed() || !ops.run_round ||
            !valid_config(cfg))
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
        _config = cfg;
        _reset_latched = false;
        _poweroff_latched = false;
        _platform_assembled = false;
        _phase = machine_phase::configured;
        return true;
    }

    bool uefi_machine::assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned,
                                                              syle_acpi_profile)) noexcept {
        if (_phase != machine_phase::configured || _platform_assembled || _tx.is_busy() || _tx.is_failed() ||
            !fwcfg || !ram_size || !init_profile)
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !init_profile(fwcfg, ram_size, _config.vcpu_count, _config.profile.acpi_profile) ||
            _tx.is_failed()) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        _platform_assembled = true;
        guard.commit();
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
        if (!is_configured() || _phase == machine_phase::faulted || _tx.is_failed())
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || (_ops.quiesce_all && !_ops.quiesce_all(_ops.ctx)) || _tx.is_failed()) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        _phase = machine_phase::quiesced;
        guard.commit();
        return true;
    }

    bool uefi_machine::flush_storage() noexcept {
        if (!is_configured() || _phase == machine_phase::faulted || _tx.is_busy() || _tx.is_failed())
            return false;
        if (!_ops.flush_storage)
            return true;
        detail::atomic_tx_guard guard(_tx, 0u);
        if (!guard.admitted() || !_ops.flush_storage(_ops.ctx) || _tx.is_failed()) {
            _tx.latch_failed();
            _phase = machine_phase::faulted;
            return false;
        }
        guard.commit();
        return true;
    }

    bool uefi_machine::shutdown() noexcept {
        if (!quiesce() || !flush_storage())
            return false;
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
        _config = {};
        _platform_assembled = false;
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

    // The management owner serializes construction and explicit teardown.
    uefi_machine &uefi_machine_singleton() noexcept {
        if (!g_uefi_machine)
            g_uefi_machine = ::new (uefi_machine_storage) uefi_machine();
        return *g_uefi_machine;
    }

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
    return syle_uefi_machine_configure_ex(&default_machine_config, ctx, run_round, quiesce_all,
                                          flush_storage, release_all);
}

bool syle_uefi_machine_configure_ex(const syle_uefi_machine_config *cfg,
                                    void *ctx, bool (*run_round)(void *, int *),
                                    bool (*quiesce_all)(void *), bool (*flush_storage)(void *),
                                    bool (*release_all)(void *)) {
    if (!cfg || !run_round || !uefi_machine::valid_config(*cfg))
        return false;
    const auto config = *cfg;
    if (!syle_uefi_machine_reap())
        return false;
    auto &machine = uefi_machine_singleton();
    g_c_bridge = c_bridge_state{ctx, run_round, quiesce_all, flush_storage, release_all};
    const vm_exit_handlers empty_handlers{};
    const syle::boot::uefi_machine_ops ops{
        &g_c_bridge, bridge_run_round, bridge_quiesce, bridge_flush, bridge_release,
    };
    if (machine.configure(config, syle::vmx_backend_ops(), empty_handlers, ops))
        return true;
    // Failed configure has not installed the callbacks or acquired resources.
    g_uefi_machine->~uefi_machine();
    g_uefi_machine = nullptr;
    g_c_bridge = {};
    return false;
}

bool syle_uefi_machine_get_config(syle_uefi_machine_config *out) {
    if (!out || !g_uefi_machine || !g_uefi_machine->is_configured())
        return false;
    *out = g_uefi_machine->config();
    return true;
}

syle_uefi_machine_phase syle_uefi_machine_get_phase(void) {
    return g_uefi_machine ? static_cast<syle_uefi_machine_phase>(g_uefi_machine->phase()) : SYLE_UEFI_PHASE_IDLE;
}

bool syle_uefi_machine_flush_storage(void) {
    return g_uefi_machine && g_uefi_machine->flush_storage();
}

bool syle_uefi_machine_assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned, syle_acpi_profile)) {
    return g_uefi_machine && g_uefi_machine->assemble_platform(fwcfg, ram_size, init_profile);
}

bool syle_uefi_machine_is_platform_assembled(void) {
    return g_uefi_machine && g_uefi_machine->is_platform_assembled();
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
