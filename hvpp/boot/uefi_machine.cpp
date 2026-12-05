#include "uefi_machine.hpp"

#include <new>

#include "../hv/vmx/vmx_backend.hpp"

namespace {
    constexpr syle_uefi_machine_config default_machine_config{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u,
                                                               false, false, false, SYLE_STORAGE_LEGACY_VIRTIO};
}

namespace syle::boot {

    bool uefi_machine::configure(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                 const uefi_machine_ops &ops) noexcept {
        return configure(default_machine_config, backend, handlers, ops);
    }

    bool uefi_machine::configure(const syle_uefi_machine_config &cfg, const hv_backend_ops &backend,
                                 const vm_exit_handlers &handlers, const uefi_machine_ops &ops) noexcept {
        if (_configured || is_faulted() || _tx.is_busy() || !valid_config(cfg))
            return false;
        if (!_hv.bind_backend(&backend))
            return false;
        if (!_dispatcher.bind(handlers, &backend))
            return false;

        if (!_chipset.bind(platform_signals()))
            return false;

        _ops = ops;
        _config = cfg;
        _reset_latched = false;
        _poweroff_latched = false;
        _platform_assembled = false;
        _configured = true;
        return true;
    }

    vm_devices::irq_sink uefi_machine::platform_signals() noexcept {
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
        return sink;
    }

    bool uefi_machine::assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned,
                                                              syle_acpi_profile)) noexcept {
        if (!_configured || _platform_assembled || is_faulted() || _tx.is_busy() || !fwcfg || !ram_size || !init_profile)
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !init_profile(fwcfg, ram_size, _config.vcpu_count, _config.profile.acpi_profile) ||
            is_faulted())
            return fault();
        _platform_assembled = true;
        guard.commit();
        return true;
    }

    bool uefi_machine::fault() noexcept {
        _faulted = true;
        _tx.latch_failed();
        return false;
    }

    bool uefi_machine::perform(bool (*action)(void *) noexcept) noexcept {
        if (!_configured || is_faulted() || _tx.is_busy())
            return false;
        if (!action)
            return true;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !action(_ops.ctx) || is_faulted())
            return fault();
        guard.commit();
        return true;
    }

    bool uefi_machine::select_storage(syle_storage_backend backend) noexcept {
        if (!_configured || is_faulted() || _tx.is_busy() || !valid_storage_backend(backend))
            return false;
        _config.storage_backend = backend;
        return true;
    }

    bool uefi_machine::quiesce() noexcept {
        return perform(_ops.quiesce_all);
    }

    bool uefi_machine::flush_storage() noexcept {
        return perform(_ops.flush_storage);
    }

    bool uefi_machine::reap() noexcept {
        // Recovery may start with a latched fault. Still exclude callback reentry.
        uint32_t expected = detail::atomic_tx_state::unlocked;
        if (!__atomic_compare_exchange_n(&_tx.owner_cpu, &expected, 0u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return false;
        if (_ops.release_all && !_ops.release_all(_ops.ctx)) {
            (void)fault();
            __atomic_store_n(&_tx.owner_cpu, detail::atomic_tx_state::unlocked, __ATOMIC_RELEASE);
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
        _configured = false;
        _faulted = false;
        _tx.reset();
        return true;
    }

}  // namespace syle::boot

namespace {

    struct c_bridge_state {
            void *ctx{};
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

bool syle_uefi_machine_configure(const syle_uefi_machine_config *cfg, void *ctx,
                                 bool (*quiesce_all)(void *), bool (*flush_storage)(void *),
                                 bool (*release_all)(void *)) {
    if (!cfg || g_uefi_machine || !uefi_machine::valid_config(*cfg))
        return false;
    auto &machine = uefi_machine_singleton();
    g_c_bridge = c_bridge_state{ctx, quiesce_all, flush_storage, release_all};
    const vm_exit_handlers empty_handlers{};
    const syle::boot::uefi_machine_ops ops{
        &g_c_bridge, bridge_quiesce, bridge_flush, bridge_release,
    };
    if (machine.configure(*cfg, syle::vmx_backend_ops(), empty_handlers, ops))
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

bool syle_uefi_machine_is_configured(void) {
    return g_uefi_machine && g_uefi_machine->is_configured();
}

bool syle_uefi_machine_is_faulted(void) {
    return g_uefi_machine && g_uefi_machine->is_faulted();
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

bool syle_uefi_machine_select_storage(enum syle_storage_backend backend) {
    return g_uefi_machine && g_uefi_machine->select_storage(backend);
}

enum syle_storage_backend syle_uefi_machine_storage_backend(void) {
    return g_uefi_machine ? g_uefi_machine->storage_backend() : SYLE_STORAGE_LEGACY_VIRTIO;
}

bool syle_uefi_machine_quiesce(void) {
    return g_uefi_machine && g_uefi_machine->quiesce();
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
