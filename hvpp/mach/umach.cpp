#include "../../hv/mach_profile.h"
#include "managed_telemetry.h"
#include "../../hv/linux_host_clock_runtime.h"
#include "umach.hpp"
#include "firmware_start.h"
#include "firmware_machine.h"
#include "../vm/persistent_runtime.h"
#include "../vm/uefi_round_driver.h"
#include "../../hv/core/firmware_vm.h"
#include "../../hv/uefi_control_abi.h"
extern "C" {
#include "../../include/syle/host_log.h"
void syle_round_failure(struct firmware_vm *, unsigned);
}

#include <cstddef>
#include <new>
#include <type_traits>

#include "../hv/hv.hpp"
#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/devices/platform_chipset.hpp"
#include "../vm/exit_dispatch.h"
#include "../vm/vcpu/irq_router.hpp"

namespace syle::mach {

    // Only the legacy host adapter injects operations. Standalone C++ objects own
    // the configuration/assembly state and do not touch global firmware state.
    struct umach::bridge {
        void *ctx{};
        bool (*quiesce_all)(void *){};
        bool (*flush_storage)(void *){};
        bool (*release_all)(void *){};
        bool (*init_profile)(ffc_state *, uint64_t, unsigned, syle_acpi_profile){};
        ffc_state *fwcfg{};

        exit_dispatcher dispatcher{};
        vm_devices::platform_chipset chipset{};
        irq_router bsp_irq{};
        bool reset_latched{};
        bool poweroff_latched{};

        bool bind() noexcept {
            const auto &ops = vmx_backend_ops();
            vm_devices::irq_sink sink{};
            sink.ctx = this;
            sink.raise_irq = [](void *raw, uint32_t gsi, bool level) noexcept {
                if (level && gsi < 240u)
                    (void)static_cast<bridge *>(raw)->bsp_irq.raise_vector(0u, static_cast<uint8_t>(0x20u + gsi));
            };
            sink.request_reset = [](void *raw) noexcept { static_cast<bridge *>(raw)->reset_latched = true; };
            sink.request_poweroff = [](void *raw) noexcept { static_cast<bridge *>(raw)->poweroff_latched = true; };
            return dispatcher.bind({}, &ops) && chipset.bind(sink);
        }
    };

    bool umach::conf(const uconf &c) noexcept {
        if (_configured || faulted() || _tx.is_busy() || !c.valid())
            return false;
        _conf = c;
        _configured = true;
        return true;
    }

    bool umach::set_stor(stor s) noexcept {
        if (!_configured || faulted() || _tx.is_busy() || (s != stor::virtio && s != stor::nvme))
            return false;
        _conf.stor_mode = s;
        return true;
    }

    bool umach::setup() noexcept {
        return setup_ram(_conf.ram_sz);
    }

    bool umach::setup_ram(uint64_t bytes) noexcept {
        if (!_configured || _assembled || faulted() || _tx.is_busy() || !bytes)
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted())
            return false;
        if (_bridge) {
            const auto profile = _conf.acpi_mode == acpi::full ? SYLE_ACPI_PROFILE_FULL_PC : SYLE_ACPI_PROFILE_MINIMAL;
            if (!_bridge->init_profile || !_bridge->fwcfg ||
                !_bridge->init_profile(_bridge->fwcfg, bytes, _conf.vcpus, profile) || faulted())
                return false;
        }
        _conf.ram_sz = bytes;
        _assembled = true;
        guard.commit();
        return true;
    }

    bool umach::perform(op action) noexcept {
        if (!_configured || faulted() || _tx.is_busy())
            return false;
        if (!_bridge)
            return true;
        const auto fn = action == op::quiesce ? _bridge->quiesce_all : _bridge->flush_storage;
        if (!fn)
            return true;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !fn(_bridge->ctx) || faulted())
            return false;
        guard.commit();
        return true;
    }

    bool umach::quiesce() noexcept { return perform(op::quiesce); }
    bool umach::flush() noexcept { return perform(op::flush); }

    bool umach::reap() noexcept {
        uint32_t expected = detail::atomic_tx_state::unlocked;
        if (!__atomic_compare_exchange_n(&_tx.owner_cpu, &expected, 0u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return false;
        if (_bridge && _bridge->release_all && !_bridge->release_all(_bridge->ctx)) {
            _tx.latch_failed();
            __atomic_store_n(&_tx.owner_cpu, detail::atomic_tx_state::unlocked, __ATOMIC_RELEASE);
            return false;
        }
        if (_bridge) {
            _bridge->dispatcher.reset();
            _bridge->chipset.reset();
            _bridge->bsp_irq.reset();
            _bridge = nullptr;
        }
        _configured = _assembled = false;
        _conf = {};
        _tx.reset();
        return true;
    }

    bool umach::ready() const noexcept { return _assembled && !faulted(); }
    bool umach::faulted() const noexcept { return _tx.is_failed(); }
    const uconf &umach::cur_conf() const noexcept { return _conf; }

#if !defined(SYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE)
    struct umach_c_access {
        using bridge = umach::bridge;

        static bool conf(umach &machine, bridge &state, const uconf &cfg) noexcept {
            if (!cfg.valid() || !state.bind() || !machine.conf(cfg))
                return false;
            machine._bridge = &state;
            return true;
        }

        static bool configured(const umach &machine) noexcept { return machine._configured; }
        // The legacy ABI reports the historical assembly receipt even after a later fault.
        static bool assembled(const umach &machine) noexcept { return machine._assembled; }

        static bool setup(umach &machine, ffc_state *fwcfg, uint64_t ram,
                          bool (*init)(ffc_state *, uint64_t, unsigned, syle_acpi_profile)) noexcept {
            if (!machine._bridge || !machine._configured || machine._assembled || machine.faulted() ||
                machine._tx.is_busy() || !fwcfg || !ram || !init)
                return false;
            auto &state = *machine._bridge;
            state.fwcfg = fwcfg;
            state.init_profile = init;
            const bool ok = machine.setup_ram(ram);
            state.fwcfg = nullptr;
            state.init_profile = nullptr;
            return ok;
        }
    };
#endif

}  // namespace syle::mach

// Host lifecycle fixtures can provide the legacy C bridge to the real control path.
#if !defined(SYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE)
namespace {
    using namespace syle::mach;
    constinit umach machine;
    using legacy_bridge = umach_c_access::bridge;
    alignas(legacy_bridge) constinit unsigned char legacy_storage[sizeof(legacy_bridge)]{};
    constinit legacy_bridge *legacy{};
    constinit syle_vm_profile configured_profile{};

    void destroy_legacy() noexcept {
        legacy->~legacy_bridge();
        legacy = nullptr;
    }

    bool translate(const syle_uefi_machine_config &cfg, uconf &out) noexcept {
        using raw_acpi = std::underlying_type_t<syle_acpi_profile>;
        raw_acpi profile{};
        __builtin_memcpy(&profile, &cfg.profile.acpi_profile, sizeof profile);
        if ((profile != SYLE_ACPI_PROFILE_MINIMAL && profile != SYLE_ACPI_PROFILE_FULL_PC) ||
            (cfg.storage_backend != SYLE_STORAGE_LEGACY_VIRTIO && cfg.storage_backend != SYLE_STORAGE_PASSTHROUGH_NVME))
            return false;
        out = {profile == SYLE_ACPI_PROFILE_FULL_PC ? acpi::full : acpi::min,
               cfg.storage_backend == SYLE_STORAGE_PASSTHROUGH_NVME ? stor::nvme : stor::virtio,
               cfg.vcpu_count, 0, cfg.generation, cfg.nested_enabled, cfg.passthrough_enabled, cfg.allow_warm_reset,
               cfg.msr_bmp, cfg.high_ram, cfg.tsc_sync, cfg.s5_menu};
        return out.valid();
    }
}

extern "C" {

bool syle_uefi_machine_configure(const syle_uefi_machine_config *cfg, void *ctx,
                                 bool (*quiesce_all)(void *), bool (*flush_storage)(void *),
                                 bool (*release_all)(void *)) {
    uconf translated{};
    if (!cfg || legacy || !translate(*cfg, translated))
        return false;
    legacy = ::new (legacy_storage) legacy_bridge();
    legacy->ctx = ctx;
    legacy->quiesce_all = quiesce_all;
    legacy->flush_storage = flush_storage;
    legacy->release_all = release_all;
    if (umach_c_access::conf(machine, *legacy, translated)) {
        configured_profile = cfg->profile;
        return true;
    }
    configured_profile = {};
    destroy_legacy();
    return false;
}

bool syle_uefi_machine_get_config(syle_uefi_machine_config *out) {
    if (!out || !syle_uefi_machine_is_configured())
        return false;
    const auto &c = machine.cur_conf();
    syle_vm_profile profile = configured_profile;
    profile.acpi_profile = c.acpi_mode == acpi::full ? SYLE_ACPI_PROFILE_FULL_PC : SYLE_ACPI_PROFILE_MINIMAL;
    profile.cpu_count = c.vcpus;
    profile.smp = c.vcpus > 1;
    profile.nested = c.nested;
    profile.pci_passthrough = c.pt;
    profile.warm_restart = c.warm_rst;
    profile.msr_bitmap = c.msr_bmp;
    profile.high_ram = c.high_ram;
    profile.tsc_sync = c.tsc_sync;
    profile.s5_menu = c.s5_menu;
    *out = {profile,
            c.vcpus, c.gen, c.nested, c.pt, c.warm_rst, syle_uefi_machine_storage_backend(),
            c.msr_bmp, c.high_ram, c.tsc_sync, c.s5_menu};
    return true;
}

bool syle_uefi_machine_is_configured(void) { return umach_c_access::configured(machine); }
bool syle_uefi_machine_is_faulted(void) { return machine.faulted(); }
bool syle_uefi_machine_flush_storage(void) { return machine.flush(); }

bool syle_uefi_machine_assemble_platform(ffc_state *fwcfg, uint64_t ram_size,
                                         bool (*init_profile)(ffc_state *, uint64_t, unsigned, syle_acpi_profile)) {
    return umach_c_access::setup(machine, fwcfg, ram_size, init_profile);
}

bool syle_uefi_machine_is_platform_assembled(void) { return umach_c_access::assembled(machine); }

bool syle_uefi_machine_select_storage(syle_storage_backend backend) {
    if (backend == SYLE_STORAGE_LEGACY_VIRTIO)
        return machine.set_stor(stor::virtio);
    if (backend == SYLE_STORAGE_PASSTHROUGH_NVME)
        return machine.set_stor(stor::nvme);
    return false;
}

syle_storage_backend syle_uefi_machine_storage_backend(void) {
    return machine.cur_conf().stor_mode == stor::nvme ? SYLE_STORAGE_PASSTHROUGH_NVME : SYLE_STORAGE_LEGACY_VIRTIO;
}

bool syle_uefi_machine_quiesce(void) { return machine.quiesce(); }

bool syle_uefi_machine_reap(void) {
    if (!syle_uefi_machine_is_configured())
        return true;
    if (!machine.reap())
        return false;
    destroy_legacy();
    return true;
}

}  // extern "C"
#endif

#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
#include "../vmm.hpp"
#else
extern "C" {
bool hv_management_register(const guest_backend *, void *, const hv_instance_resources *, void *);
bool syle_hv_bind_lane_access(uint32_t, const struct syle_host_lane_access *);
bool syle_vm_bind_execution(const struct vm_run_ops *, uint64_t budget);
bool syle_vm_run(void *context, struct vm_run_result *);
}
#endif

namespace {
    auto &io_for(void *ctx) {
        return *static_cast<syle_uefi_control_io *>(ctx);
    }

    int prepare(void *ctx, uint64_t profile) {
        auto &io = io_for(ctx);
        if (io.state->owned || io.state->generation == UINT64_MAX)
            return 1;
        return syle_machine_create(io.machine, profile);
    }

    int start(void *ctx) {
        auto &io = io_for(ctx);
        if (!io.state->prepared || io.state->failed)
            return 1;
        return io.start(io.ctx);
    }

    int stop(void *ctx) {
        auto &io = io_for(ctx);
        return syle_machine_stop(io.machine);
    }

    int release(void *ctx) {
        auto &io = io_for(ctx);
        return syle_machine_release(io.machine);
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

    int change_cpus(void *ctx, bool acquire) {
        auto &io = io_for(ctx);
        if (io.state->owned || (!acquire && *io.bsp_host_dirty))
            return 1;
        return syle::hv_runtime::host_cpus(acquire, *io.memory_ops, *io.bsp_native, false, io.fatal);
    }

    bool quiesce_firmware(syle_uefi_control_io &io) {
        return syle_firmware_quiesce(static_cast<firmware_vm *>(io.ctx), io.drop_nested, io.present_final);
    }

    bool flush_firmware(syle_uefi_control_io &io) {
        return syle_firmware_flush(static_cast<firmware_vm *>(io.ctx));
    }

    bool release_firmware(syle_uefi_control_io &io) {
        return syle_firmware_unbind_devices(static_cast<firmware_vm *>(io.ctx));
    }

    bool project_firmware_profile(const syle_uefi_control_io &io, syle_uefi_control_profile &out) {
        const auto *build = syle_mach_active_profile();
        if (!build)
            return false;
        const unsigned cpus = !build->guest_smp ? 1 : io.active_vcpus ? *io.active_vcpus : io.default_vcpus;
        const unsigned lanes = build->host_parallel ? io.lane_capacity : 1;
        return syle_uefi_project_profile(&out, build, cpus, lanes, io.nested_enabled && *io.nested_enabled);
    }

    constexpr uint64_t run_budget = 64;

#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    syle::host_ops make_uefi_host_ops(syle_uefi_control_io &io) noexcept {
        syle::host_ops ops{};
        ops.pages.ctx = const_cast<sg_memory_ops *>(io.memory_ops);
        ops.pages.alloc_page = [](void *ctx, uint64_t &out_hpa, void *&out_va) noexcept -> bool {
            const auto *mem = static_cast<const sg_memory_ops *>(ctx);
            if (!mem || !mem->allocate || !mem->map)
                return false;
            const uint64_t pa = mem->allocate(mem->context);
            if (!pa)
                return false;
            void *va = mem->map(mem->context, pa);
            if (!va) {
                if (mem->release)
                    (void)mem->release(mem->context, pa);
                return false;
            }
            out_hpa = pa;
            out_va = va;
            return true;
        };
        ops.pages.free_page = [](void *ctx, uint64_t hpa, void *) noexcept {
            const auto *mem = static_cast<const sg_memory_ops *>(ctx);
            if (mem && mem->release && hpa)
                (void)mem->release(mem->context, hpa);
        };
        ops.pages.try_free_page = [](void *ctx, uint64_t hpa, void *) noexcept -> bool {
            const auto *mem = static_cast<const sg_memory_ops *>(ctx);
            return mem && mem->release && hpa && mem->release(mem->context, hpa);
        };
        ops.smp.ctx = &io;
        ops.smp.current_pcpu = [](void *) noexcept -> uint32_t {
            return syle::hv_runtime::current_pcpu();
        };
        ops.smp.pcpu_count = [](void *ctx) noexcept -> uint32_t {
            const auto &c = *static_cast<const syle_uefi_control_io *>(ctx);
            return c.lane_capacity ? c.lane_capacity : 1u;
        };
        ops.smp.broadcast_invept = [](void *, uint16_t, uint64_t root_token) noexcept -> bool {
            return syle::hv_runtime::invalidate_root(root_token);
        };
        ops.smp.call_on_pcpu = [](void *, uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx,
                                  uint64_t token) noexcept -> syle::smp_call_status {
            return static_cast<syle::smp_call_status>(
                syle::hv_runtime::call_on_pcpu(target_pcpu, fn, fn_ctx, token));
        };
        ops.smp.is_call_retired = [](void *, uint32_t target_pcpu, uint64_t token) noexcept -> bool {
            return syle::hv_runtime::is_call_retired(target_pcpu, token);
        };
        return ops;
    }
#endif
}

bool syle::mach::install() noexcept {
    auto *io = syle_uefi_control_provider();
    if (!io || !io->ctx || !io->state || io->state->installed || !io->disk_seed || !*io->disk_seed ||
        !io->machine || io->machine->io != io || io->machine->vm != io->ctx || !io->start || !io->installed ||
        !io->memory_ops || !io->bsp_native || !io->bsp_host_dirty || !io->fatal ||
        !io->entry_observed || !io->snapshot)
        return false;
    constexpr guest_backend backend{prepare, start, stop, release, send, recv, space};
    constexpr hv_instance_resources resources{
        [](void *ctx) { return change_cpus(ctx, true); },
        [](void *ctx) { return change_cpus(ctx, false); },
    };
    constexpr syle_host_lane_access lanes{nullptr,
        [](void *, uint32_t lane, uint32_t field, uint64_t *value) {
            return value && syle::hv_runtime::read_lane(lane, field, *value);
        },
        [](void *, uint32_t lane, uint32_t field, uint64_t value) {
            return syle::hv_runtime::write_lane(lane, field, value);
        },
    };
    syle_uefi_control_profile profile{};
    if (!project_firmware_profile(*io, profile))
        return false;
    vm_run_ops execution{};
    auto *vm = static_cast<firmware_vm *>(io->ctx);
    if (!profile.lane_count || !syle_uefi_round_bind(vm, &execution))
        return false;
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    auto *vmm = syle::register_machine(backend, io, resources, io);
    if (!vmm)
        return false;
    const syle::host_ops ops = make_uefi_host_ops(*io);
    auto init_st = vmm->init_hv_backend<syle::vmx::backend>(ops);
#if defined(SYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE)
    if (init_st == syle::hv_status::unsupported) {
        struct host_test_vmx_backend : syle::vmx::backend {
            static syle::hv_status probe(syle::hv_caps &caps) noexcept {
                caps = {};
                caps.vendor = syle::hv_vendor::intel_vmx;
                caps.phys_addr_bits = 48u;
                return syle::hv_status::ok;
            }
        };
        init_st = vmm->init_hv_backend<host_test_vmx_backend>(ops);
    }
#endif
    if (init_st != syle::hv_status::ok || !vmm->bind_lane_access(profile.lane_count, lanes) ||
        !vmm->bind_execution(execution, run_budget)) {
        (void)vmm->shutdown();
        return false;
    }
    vm->vmm_owner = vmm;
#else
    if (!hv_management_register(&backend, io, &resources, io) ||
        !syle_hv_bind_lane_access(profile.lane_count, &lanes) ||
        !syle_vm_bind_execution(&execution, run_budget))
        return false;
#endif
    io->installed(io->ctx);
    io->state->installed = true;
    return true;
}

bool syle_umach_install() { return syle::mach::install(); }
bool syle_uefi_machine_install() { return syle_umach_install(); }

bool syle_uefi_control_configure(syle_uefi_control_io *io) {
    syle_uefi_control_profile profile{};
    if (!project_firmware_profile(*io, profile))
        return false;
    profile.machine.generation = io->state->generation;
    // The legacy coordinator borrows this control binding for its transaction
    // lifetime. Device work stays in Machine/VM, not in the C provider.
    return syle_uefi_machine_configure(&profile.machine, io,
        [](void *p) { return quiesce_firmware(*static_cast<syle_uefi_control_io *>(p)); },
        [](void *p) { return flush_firmware(*static_cast<syle_uefi_control_io *>(p)); },
        [](void *p) { return release_firmware(*static_cast<syle_uefi_control_io *>(p)); });
}

int syle_uefi_control_run(syle_uefi_control_io *io, bool resuming) {
    if ((!syle_uefi_machine_is_configured() &&
         (resuming || io->state->running || !syle_uefi_control_configure(io))) ||
        syle_uefi_machine_is_faulted()) {
        syle_round_failure(static_cast<firmware_vm *>(io->ctx), __LINE__);
        return 1;
    }
    vm_run_result result{};
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    auto *vmm = static_cast<syle::vmm *>(static_cast<firmware_vm *>(io->ctx)->vmm_owner);
    if (vmm && vmm->run(io->ctx, result))
        return 0;
#else
    if (syle_vm_run(io->ctx, &result))
        return 0;
#endif
    syle_round_failure(static_cast<firmware_vm *>(io->ctx), __LINE__);
    return 1;
}

int syle_uefi_control_stop(syle_uefi_control_io *io) {
    auto &s = *io->state;
    if (s.prepared && !s.failed && !s.paused) {
        if ((io->block_job && !syle_persistent_drain(static_cast<firmware_vm *>(io->ctx), io->block_job)) ||
            !(s.running ? syle_uefi_machine_quiesce() : quiesce_firmware(*io)) ||
            !(s.running ? syle_uefi_machine_flush_storage() : flush_firmware(*io)) ||
            !io->snapshot(io->ctx, &s.stop_hash)) {
            s.failed = true;
            return 1;
        }
        s.entries_at_stop = *io->entry_observed;
        s.paused = true;
        s.running = false;
        log_text("FMG.STOP generation="); log_hex(s.generation);
        log_text(" entries="); log_hex(s.entries_at_stop);
        log_text(" state_hash="); log_hex(s.stop_hash);
        log_text(" running=0 retained=1\n");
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
    return syle_uefi_machine_reap() && release_firmware(*io);
}

bool syle_uefi_control_resume(syle_uefi_control_io *io, uint64_t *resume_hash) {
    const auto &s = *io->state;
    if (!s.paused)
        return true;
    if (*io->entry_observed == s.entries_at_stop && io->snapshot(io->ctx, resume_hash) &&
        *resume_hash == s.stop_hash && syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted())
        return true;
    syle_round_failure(static_cast<firmware_vm *>(io->ctx), __LINE__);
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
    if (io->prepare_started)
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

extern "C" bool syle_uefi_project_profile(syle_uefi_control_profile *out, const syle_mach_profile *build,
                                            unsigned vcpus, unsigned lanes, bool nested) {
    // Installation consumes lane_count before reserve determines a dynamic vCPU count.
    if (!out || !build || !lanes)
        return false;
    *out = {};
    const syle_vm_profile projected = SYLE_VM_PROFILE_INIT_FROM_MACH(build, vcpus, nested);
    out->machine.profile = projected;
    out->machine.vcpu_count = vcpus;
    out->machine.nested_enabled = projected.nested;
    out->machine.passthrough_enabled = build->passthrough_default;
    out->machine.allow_warm_reset = build->warm_restart;
    out->machine.msr_bmp = build->msr_bmp;
    out->machine.high_ram = build->high_ram;
    out->machine.tsc_sync = build->tsc_sync;
    out->machine.s5_menu = build->s5_menu;
    out->machine.storage_backend = SYLE_STORAGE_LEGACY_VIRTIO;
    out->lane_count = lanes;
    return true;
}
