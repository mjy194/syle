#include "umach.hpp"

#include <new>
#include <stddef.h>

#include "../hv/vmx/vmx_backend.hpp"

namespace {
    constexpr syle_uefi_machine_config default_machine_config{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u,
                                                               false, false, false, SYLE_STORAGE_LEGACY_VIRTIO};
}

namespace syle::mach {

    bool umach::conf(const hv_backend_ops &backend, const vm_exit_handlers &handlers,
                                 const umach_ops &ops) noexcept {
        return conf(default_machine_config, backend, handlers, ops);
    }

    bool umach::conf(const syle_uefi_machine_config &cfg, const hv_backend_ops &backend,
                                 const vm_exit_handlers &handlers, const umach_ops &ops) noexcept {
        if (_configured || faulted() || _tx.is_busy() || !valid_config(cfg))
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

    bool umach::conf(const umach_conf &cfg, void *ctx, bool (*quiesce)(void *) noexcept,
                     bool (*flush)(void *) noexcept, bool (*release)(void *) noexcept) noexcept {
        const vm_exit_handlers handlers{};
        return conf(cfg, vmx_backend_ops(), handlers, {ctx, quiesce, flush, release});
    }

    vm_devices::irq_sink umach::platform_signals() noexcept {
        vm_devices::irq_sink sink{};
        sink.ctx = this;
        sink.raise_irq = [](void *raw, uint32_t gsi, bool level) noexcept {
            if (level && gsi < 240u)
                (void)static_cast<umach *>(raw)->_bsp_irq.raise_vector(0u, static_cast<uint8_t>(0x20u + gsi));
        };
        sink.request_reset = [](void *raw) noexcept { static_cast<umach *>(raw)->_reset_latched = true; };
        sink.request_poweroff = [](void *raw) noexcept {
            static_cast<umach *>(raw)->_poweroff_latched = true;
        };
        return sink;
    }

    bool umach::setup(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned,
                                                              syle_acpi_profile)) noexcept {
        if (!_configured || _platform_assembled || faulted() || _tx.is_busy() || !fwcfg || !ram_size || !init_profile)
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !init_profile(fwcfg, ram_size, _config.vcpu_count, _config.profile.acpi_profile) ||
            faulted())
            return fault();
        _platform_assembled = true;
        guard.commit();
        return true;
    }

    bool umach::fault() noexcept {
        _faulted = true;
        _tx.latch_failed();
        return false;
    }

    bool umach::perform(bool (*action)(void *) noexcept) noexcept {
        if (!_configured || faulted() || _tx.is_busy())
            return false;
        if (!action)
            return true;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !action(_ops.ctx) || faulted())
            return fault();
        guard.commit();
        return true;
    }

    bool umach::select_storage(syle_storage_backend backend) noexcept {
        if (!_configured || faulted() || _tx.is_busy() || !valid_storage_backend(backend))
            return false;
        _config.storage_backend = backend;
        return true;
    }

    bool umach::quiesce() noexcept {
        return perform(_ops.quiesce_all);
    }

    bool umach::flush() noexcept {
        return perform(_ops.flush_storage);
    }

    bool umach::reap() noexcept {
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

}  // namespace syle::mach

// Host lifecycle fixtures can provide the C bridge while testing the real control path.
#if !defined(SYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE)
namespace {

    struct c_bridge_state {
            void *ctx{};
            bool (*quiesce_all)(void *){};
            bool (*flush_storage)(void *){};
            bool (*release_all)(void *){};
    };

    using syle::mach::umach;
    alignas(umach) constinit unsigned char uefi_machine_storage[sizeof(umach)]{};
    constinit umach *g_uefi_machine{};
    constinit c_bridge_state g_c_bridge{};

    // The management owner serializes construction and explicit teardown.
    umach &uefi_machine_singleton() noexcept {
        if (!g_uefi_machine)
            g_uefi_machine = ::new (uefi_machine_storage) umach();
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
    if (!cfg || g_uefi_machine || !umach::valid_config(*cfg))
        return false;
    auto &machine = uefi_machine_singleton();
    g_c_bridge = c_bridge_state{ctx, quiesce_all, flush_storage, release_all};
    const vm_exit_handlers empty_handlers{};
    const syle::mach::umach_ops ops{
        &g_c_bridge, bridge_quiesce, bridge_flush, bridge_release,
    };
    if (machine.conf(*cfg, syle::vmx_backend_ops(), empty_handlers, ops))
        return true;
    // Failed configure has not installed the callbacks or acquired resources.
    g_uefi_machine->~umach();
    g_uefi_machine = nullptr;
    g_c_bridge = {};
    return false;
}

bool syle_uefi_machine_get_config(syle_uefi_machine_config *out) {
    if (!out || !g_uefi_machine || !g_uefi_machine->configured())
        return false;
    *out = g_uefi_machine->config();
    return true;
}

bool syle_uefi_machine_is_configured(void) {
    return g_uefi_machine && g_uefi_machine->configured();
}

bool syle_uefi_machine_is_faulted(void) {
    return g_uefi_machine && g_uefi_machine->faulted();
}

bool syle_uefi_machine_flush_storage(void) {
    return g_uefi_machine && g_uefi_machine->flush();
}

bool syle_uefi_machine_assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned, syle_acpi_profile)) {
    return g_uefi_machine && g_uefi_machine->setup(fwcfg, ram_size, init_profile);
}

bool syle_uefi_machine_is_platform_assembled(void) {
    return g_uefi_machine && g_uefi_machine->assembled();
}

bool syle_uefi_machine_select_storage(enum syle_storage_backend backend) {
    return g_uefi_machine && g_uefi_machine->select_storage(backend);
}

enum syle_storage_backend syle_uefi_machine_storage_backend(void) {
    return g_uefi_machine ? g_uefi_machine->storage() : SYLE_STORAGE_LEGACY_VIRTIO;
}

bool syle_uefi_machine_quiesce(void) {
    return g_uefi_machine && g_uefi_machine->quiesce();
}

bool syle_uefi_machine_reap(void) {
    if (!g_uefi_machine)
        return true;
    if (!g_uefi_machine->reap())
        return false;
    g_uefi_machine->~umach();
    g_uefi_machine = nullptr;
    g_c_bridge = {};
    return true;
}

}  // extern "C"
#endif

static_assert(offsetof(syle_uefi_control_io, round) == 0);

extern "C" bool hv_management_register(const guest_backend *, void *, const hv_instance_resources *, void *);

namespace {
    auto &io_for(void *ctx) {
        return *reinterpret_cast<syle_uefi_control_io *>(static_cast<syle_uefi_round_io *>(ctx));
    }

    int prepare(void *ctx, uint64_t profile) {
        auto &io = io_for(ctx);
        if (io.state->owned || io.state->generation == UINT64_MAX)
            return 1;
        return io.prepare(io.ctx, profile);
    }

    int start(void *ctx) {
        auto &io = io_for(ctx);
        if (!io.state->prepared || io.state->failed)
            return 1;
        return io.start(io.ctx);
    }

    int stop(void *ctx) {
        auto &io = io_for(ctx);
        return io.stop_in_host(io.ctx);
    }

    int release(void *ctx) {
        auto &io = io_for(ctx);
        return io.release(io.ctx);
    }

    int send(void *ctx, uint8_t value) {
        return ctx ? firmware_control_send(io_for(ctx).state, value) : -SYLE_GUEST_EBACKEND;
    }

    int recv(void *ctx) {
        return ctx ? firmware_control_recv(io_for(ctx).state) : -SYLE_GUEST_EBACKEND;
    }

    int space(void *ctx) {
        return ctx ? firmware_control_space(io_for(ctx).state) : -SYLE_GUEST_EBACKEND;
    }

    constexpr uint64_t run_budget = 64;
    constexpr guest_backend backend{prepare, start, stop, release, send, recv, space};
}

bool syle::mach::install() {
    auto *io = syle_uefi_control_provider();
    if (!io || !io->ctx || !io->state || io->state->installed || !io->ready || !io->ready(io->ctx) ||
        !io->prepare || !io->start || !io->stop_in_host || !io->release || !io->installed ||
        !io->profile || !io->quiesce || !io->flush || !io->release_devices || !io->drain ||
        !io->snapshot || !io->entries || !io->stopped || !io->failure)
        return false;
    syle_uefi_control_profile profile{};
    io->profile(io->ctx, &profile);
    vm_run_ops execution{};
    if (!profile.lane_count || !syle_uefi_round_build(&io->round, &execution) ||
        !hv_management_register(&backend, &io->round, &io->resources, io->resource_context) ||
        !syle_hv_bind_lane_access(profile.lane_count, &io->lane) ||
        !syle_vm_bind_execution(&execution, run_budget))
        return false;
    io->installed(io->ctx);
    io->state->installed = true;
    return true;
}

bool syle_umach_install() { return syle::mach::install(); }
bool syle_uefi_machine_install() { return syle_umach_install(); }

bool syle_uefi_control_configure(syle_uefi_control_io *io) {
    syle_uefi_control_profile profile{};
    io->profile(io->ctx, &profile);
    profile.machine.generation = io->state->generation;
    return syle_uefi_machine_configure(&profile.machine, io->ctx, io->quiesce, io->flush, io->release_devices);
}

int syle_uefi_control_run(syle_uefi_control_io *io, bool resuming) {
    if ((!syle_uefi_machine_is_configured() &&
         (resuming || io->state->running || !syle_uefi_control_configure(io))) ||
        syle_uefi_machine_is_faulted()) {
        io->failure(io->ctx, __LINE__);
        return 1;
    }
    vm_run_result result{};
    if (syle_vm_run(&io->round, &result))
        return 0;
    io->failure(io->ctx, __LINE__);
    return 1;
}

int syle_uefi_control_stop(syle_uefi_control_io *io) {
    auto &s = *io->state;
    if (s.prepared && !s.failed && !s.paused) {
        if (!io->drain(io->ctx) ||
            !(s.running ? syle_uefi_machine_quiesce() : io->quiesce(io->ctx)) ||
            !(s.running ? syle_uefi_machine_flush_storage() : io->flush(io->ctx)) ||
            !io->snapshot(io->ctx, &s.stop_hash)) {
            s.failed = true;
            return 1;
        }
        s.entries_at_stop = io->entries(io->ctx);
        s.paused = true;
        s.running = false;
        io->stopped(io->ctx);
    } else if (s.running) {
        if (!syle_uefi_machine_quiesce()) {
            s.failed = true;
            return 1;
        }
        s.running = false;
    }
    return 0;
}

bool syle_uefi_control_reap(syle_uefi_control_io *io) {
    /* Early preparation failure may precede coordinator registration. */
    return syle_uefi_machine_reap() && io->release_devices(io->ctx);
}

bool syle_uefi_control_resume(syle_uefi_control_io *io, uint64_t *resume_hash) {
    const auto &s = *io->state;
    if (!s.paused)
        return true;
    if (io->entries(io->ctx) == s.entries_at_stop && io->snapshot(io->ctx, resume_hash) &&
        *resume_hash == s.stop_hash && syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted())
        return true;
    io->failure(io->ctx, __LINE__);
    return false;
}

int syle_uefi_control_prepare(syle_uefi_control_io *io, uint64_t profile) {
    auto &s = *io->state;
    if (s.owned || s.generation == UINT64_MAX)
        return 1;
    bool retain_baseline = false;
    uint64_t baseline = 0;
    if (!io->reserve(io->ctx, profile, &retain_baseline, &baseline))
        return 1;
    s.owned = true;
    s.failed = s.paused = s.running = false;
    if (!retain_baseline)
        s.baseline_pages = baseline;
    ++s.generation;
    io->prepare_started(io->ctx);
    if (!syle_uefi_control_configure(io)) {
        s.failed = true;
        io->prepare_failed(io->ctx);
        return 1;
    }
    if (!io->activate(io->ctx)) {
        s.failed = true;
        return 1;
    }
    s.prepared = true;
    io->prepare_complete(io->ctx);
    return 0;
}

void syle_uefi_control_retire(syle_uefi_control_io *io) {
    auto &s = *io->state;
    s.owned = s.prepared = s.running = s.paused = false;
}

namespace syle::mach {

uint64_t managed_hash(uint64_t h, const void *data, size_t len) noexcept {
    if (!data && len) {
        return h;
    }
    const auto *b = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= b[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

bool managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                              bool (*vmread)(void *ctx, uint32_t field, uint64_t *value), uint64_t &out) noexcept {
    if ((!fields && count) || !vmread) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        uint64_t v = 0;
        if (!vmread(ctx, fields[i], &v)) {
            return false;
        }
        h = managed_hash(h, &v, sizeof v);
    }
    out = h;
    return true;
}

bool managed_clock_sample_ns(const lhcr_source &src, uint64_t &out) noexcept {
    lhc_sample sample{};
    if (!src.sample || !src.properties.verified || !src.properties.invariant || src.properties.hz < 1000000u ||
        src.properties.hz > UINT64_C(10000000000) || !src.sample(src.ctx, &sample) ||
        sample.epoch != src.properties.epoch || sample.cpu != src.properties.cpu) {
        return false;
    }
    const uint64_t seconds = sample.tsc / src.properties.hz;
    const uint64_t fraction = (sample.tsc % src.properties.hz) * UINT64_C(1000000000) / src.properties.hz;
    if (seconds > (UINT64_MAX - fraction) / UINT64_C(1000000000)) {
        return false;
    }
    out = seconds * UINT64_C(1000000000) + fraction;
    return true;
}

}  // namespace syle::mach

extern "C" {

uint64_t syle_managed_hash(uint64_t h, const void *data, size_t len) {
    return syle::mach::managed_hash(h, data, len);
}

bool syle_managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                                   bool (*vmread)(void *, uint32_t, uint64_t *), uint64_t *out) {
    return out && syle::mach::managed_hash_vmcs_fields(h, fields, count, ctx, vmread, *out);
}

bool syle_managed_clock_sample_ns(const struct lhcr_source *src, uint64_t *out) {
    return src && out && syle::mach::managed_clock_sample_ns(*src, *out);
}

}  // extern "C"
