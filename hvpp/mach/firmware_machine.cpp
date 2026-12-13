#include "firmware_machine.h"

#include "boot_storage.h"
#include "mach_mem_api.h"
#include "firmware_mem_binding.hpp"
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
#include "../vmm.hpp"
#else
extern "C" struct vm_device_state *syle_vm_create_devices(void);
extern "C" bool syle_test_vmm_close_cpu(void *vmm_owner, unsigned id, struct lvs_state *state);
#endif
#include "managed_telemetry.h"
#include "../support/diag.hpp"
#include "../hv/abi/page_allocator.h"
#include "../vm/vm_cpu_legacy.h"

extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
#include "../../hv/firmware_vcpu_host.h"
#include "../../hv/firmware_boot_cpu.h"
#include "../../hv/firmware_lint0_quiet.h"
#include "../../hv/linux_vcpu_backend.h"
#include "../../hv/linux_host_clock_hv.h"
#include "../../hv/firmware_vars_rom.h"
#include "../../hv/firmware_code_rom.h"
#include "../../hv/mach_profile.h"
#include "../../hv/uefi_control_abi.h"
#include "../../include/syle/guest_control.h"
#include "../../include/syle/host_context.h"
#include "../../include/syle/host_pointer.h"
#include "../../include/syle/host_memory.h"
#include "../hv/abi/cpu_abi.h"
#include "../vm/vcpu/guest_apic.h"
}

namespace {

struct wb_probe {
    const syle_machine_assembly &ops;
};

bool check_wb(void *, uint64_t physical) {
    return paging_page_rw_wb(physical) && syle_hv_page_is_wb(physical);
}

bool prepare_memory(firmware_vm &vm, const syle_machine_assembly &o, const syle_uefi_machine_config &c) {
    auto *binding = static_cast<syle::mach::firmware_mem_binding *>(vm.memory_binding);
    if (o.retain)
        return c.allow_warm_reset && binding && binding->warm_reset(o.rom, o.rom_size);

    // Only serialized Machine assembly has access to this scratch snapshot.
    // The captured writeback proof is specific to synchronous high-RAM
    // allocation. Forward the base allocator's context unchanged.
    wb_probe probe{o};
    auto owner = *o.memory_ops;
    if (c.high_ram) {
        if (!syle_hv_capture_wb_map())
            return false;
        owner.context = &probe;
        owner.allocate = [](void *ctx) {
            const auto &native = *static_cast<wb_probe *>(ctx)->ops.memory_ops;
            return native.allocate(native.context);
        };
        owner.release = [](void *ctx, uint64_t page) {
            const auto &native = *static_cast<wb_probe *>(ctx)->ops.memory_ops;
            return native.release(native.context, page);
        };
        owner.map = [](void *ctx, uint64_t page) {
            const auto &native = *static_cast<wb_probe *>(ctx)->ops.memory_ops;
            return native.map(native.context, page);
        };
        owner.writeback = check_wb;
    }
    const bool ok = binding && binding->prepare(owner, o.rom, o.rom_size, o.vars, o.vars_size,
                                                o.host.bsp_ops->physical_bits);
    // Also restore on partial allocation failure: teardown may retain pages.
    if (vm.memory->owner.context == &probe && vm.memory->owner.writeback == check_wb)
        vm.memory->owner = *o.memory_ops;
    if (ok) {
        vm.paging_policy = fmm_profile_policy(false);
        vm.startup_paging_policy = fmm_profile_policy(true);
        vm.memory->paging_policy = &vm.paging_policy;
        vm.memory->startup_paging_policy = &vm.startup_paging_policy;
    }
    return ok;
}

bool bind_cpu(firmware_vm &vm, firmware_vcpu_execution &cpu, unsigned id, uint64_t &page, const syle_machine_assembly &o) {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    auto *vmm = static_cast<syle::vmm *>(vm.vmm_owner);
    if (!vmm || !vmm->bind_cpu(id, &cpu.state))
        return false;
#else
    (void)vm;
    (void)id;
#endif
    return firmware_vcpu_bind_state(&cpu) &&
           syle_vcpu_bind_lapic(&cpu.state, &cpu.lapic) && o.bind_arch(&cpu, &page);
}

bool close_vcpu(firmware_vm &vm, unsigned id, lvs_state *state) {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    auto *vmm = static_cast<syle::vmm *>(vm.vmm_owner);
    return vmm && vmm->close_cpu(id, state);
#else
    return syle_test_vmm_close_cpu(vm.vmm_owner, id, state);
#endif
}

bool prepare_parked_ap(firmware_vm &vm, unsigned id, const syle_machine_assembly &o) {
    auto &ap = vm.aps[id - 1];
    auto &cpu = ap.execution;
    const auto &h = o.host;
    const auto &memory = *o.memory_ops;
    if (ap.page || !lvs_init(&cpu.state) || !bind_cpu(vm, cpu, id, ap.page, o))
        return false;
#ifdef SYLE_HOST_PARALLEL
    const unsigned owner = fmp_owner(id);
#else
    constexpr unsigned owner = 0;
#endif
    if (!owner && !lvn_bind(&cpu.native, &cpu.state_ops))
        return false;
    uint64_t page = 0;
    bool borrowed_from_hv = false;
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    if (auto *vmm = static_cast<syle::vmm *>(vm.vmm_owner)) {
        if (auto *vcpu = vmm->cpu(id); vcpu && vcpu->has_hv_cpu()) {
            const auto bst = vcpu->bind_pcpu(owner);
            if (bst == syle::hv_status::ok) {
                if (vcpu->pin_pcpu(true) != syle::hv_status::ok)
                    return false;
                page = vcpu->vmcs_pa();
                borrowed_from_hv = true;
            } else if (bst != syle::hv_status::unsupported) {
                return false;
            }
        }
    }
#endif
    if (!borrowed_from_hv) {
        page = memory.allocate(memory.context);
        if (!page)
            return false;
    }
    if (!page || page == h.bsp->cpu.page || page == h.bsp->vmcs.page || fwm_owned_page(vm.memory, page)) {
        h.fatal();
        return false;
    }
    if (!borrowed_from_hv) {
        auto *region = static_cast<uint32_t *>(memory.map(memory.context, page));
        const auto bits = (h.bsp->basic & (UINT64_C(1) << 48)) ? 32 : h.bsp->caps.physical_bits;
        if (!region || (page & 4095u) || (page >> bits) || !memory.writeback(memory.context, page)) {
            if (!memory.release(memory.context, page))
                h.fatal();
            return false;
        }
        for (unsigned i = 0; i < 1024; ++i)
            region[i] = 0;
        region[0] = h.bsp->basic & 0x7fffffffu;
    }
    ap.page = page;
#ifdef SYLE_HOST_PARALLEL
    if (owner && !fmp_call(owner, FMP_BIND_VCPU, id, page))
        return false;
#endif
    if (!owner && !borrowed_from_hv && !h.bsp_ops->vmclear(h.bsp_ops->context, page)) {
        h.fatal();
        return false;
    }
    cpu.mode.cr0 = 0x60000010;
    guest_apic_init_mode(&cpu.lapic, 0, false);
    const auto &clock = vm.bsp.firmware_apic;
    if (!ft100_mmio_init(&ap.timer, clock.epoch, clock.reference, o.clock->max_gap))
        return false;
    if (!owner && !borrowed_from_hv && !lvb_switch_current(h.bsp_backend, h.bsp->vmcs.page, page))
        return false;
    const bool ok = owner || fwh_program_reset(h.bsp, h.rsp, h.rip);
    for (unsigned i = 0; i < 15; ++i)
        cpu.native.gpr[i] = h.bsp->plan.gpr[i];
    if (!owner && !lvb_switch_current(h.bsp_backend, page, h.bsp->vmcs.page)) {
        h.fatal();
        return false;
    }
    return ok;
}

bool attach_boot_storage(firmware_vm &vm, const syle_machine_assembly &o) {
    if (!o.disk_init)
        return true;
    const auto log = o.host.log;
    vro_io disk_io{};
    log("[5/6] DISK: Probing ATA / USB xHCI storage...\n");
    vm.devices->state->disk_attached = true;
    if (!o.legacy_init(&vm) || !o.seed || !vfr_bind(&vm.devices->disk_ram, vm.memory, &disk_io) ||
        !o.disk_init(&vm, disk_io, o.seed, o.seed_size)) {
        log("[ERROR] DISK backend init failed\n");
        return false;
    }
    syle::diag::on_stage("storage_ready");
    log("[5/6] DISK: Storage bound\n");
    if (!o.retain && o.pt_init && !o.pt_init(&vm))
        return false;
    return !o.has_nvme ||
           syle_uefi_select_boot_storage(o.has_nvme(), &vm.devices->disk_ram,
                                         vm.devices->disk ? &vm.devices->disk->bar : nullptr,
                                         vm.devices->disk ? &vm.devices->disk->command : nullptr,
                                         &vm.devices->state->disk_attached, log);
}

}  // namespace

namespace {

struct memory_lifecycle_binding {
    firmware_vm *vm{};
    syle_machine_host host{};
    syle_machine_sync sync{};
    bool (*pt_active)(void){};
    bool (*dma_active)(void){};
    bool (*quiesce_dma)(void){};
};

constinit memory_lifecycle_binding memory_binding{};

bool vcpu_detached(const lvh_context &host) {
    return !host.quarantined && !host.ready && !host.vmcs.page &&
           (!host.cpu.active || !host.vmcs.eptp || host.vmcs.detached);
}

bool guest_dirty(void *ptr, unsigned i) {
    return static_cast<const firmware_vm *>(ptr)->aps[i].execution.state.host_dirty;
}

syle_execution_sync memory_sync(const syle_machine_sync &s) {
    syle_execution_sync projected{};
    projected.ctx = s.vm;
    projected.vm = s.vm;
    projected.memory = s.vm->memory;
    projected.eptp = s.vm->memory->eptp;
    projected.armed_rip = s.armed_rip;
    projected.bsp_dirty = s.vm->bsp.state.host_dirty;
    projected.controller_ready = s.controller;
    projected.host_aps = s.host_aps;
    projected.host_ap_ready = s.host_ap_ready;
    projected.guest_aps = s.guest_aps;
    projected.guest_ap_dirty = guest_dirty;
    return projected;
}

syle_machine_host live_host(const firmware_vm &vm) {
    auto h = memory_binding.host;
    if (syle_mach_active_profile()->guest_smp && vm.vcpu_count)
        h.cpus = vm.vcpu_count;
    return h;
}

syle_machine_sync live_sync(const firmware_vm &vm) {
    auto s = memory_binding.sync;
    s.armed_rip = lvn_armed_rip;
    if (syle_mach_active_profile()->guest_smp && vm.vcpu_count)
        s.guest_aps = vm.vcpu_count - 1;
    return s;
}

bool memory_detached(const syle_machine_host &h, const firmware_vm &vm, const firmware_memory *mem) {
    if (mem != vm.memory || vm.bsp.state.host_dirty || vm.devices->disk_ram.active ||
        !syle_firmware_work_idle(&vm) || !vcpu_detached(*h.bsp))
        return false;
    if (h.ap_host) {
        if (!h.quiescent())
            return false;
        for (unsigned id = 1; id < h.lanes; ++id)
            if (!vcpu_detached(*h.ap_host(id)))
                return false;
    }
    for (unsigned id = 1; id < h.cpus; ++id)
        if (vm.aps[id - 1].page || vm.aps[id - 1].execution.state.host_dirty)
            return false;
#ifdef SYLE_NESTED_VMX
    for (unsigned id = 0; vm.nested_enabled && id < h.cpus; ++id) {
        const auto &n = vm.nested[id];
        if (n.cpu.page || n.composed.root || n.composed_budget.pages || n.win_ept.root_hpa || n.win_ept.pages)
            return false;
    }
#endif
    return true;
}

bool bound_can_release(void *ctx, const firmware_memory *mem) {
    if (!ctx || ctx != memory_binding.vm)
        return false;
    const auto &vm = *static_cast<const firmware_vm *>(ctx);
    const auto h = live_host(vm);
    return memory_detached(h, vm, mem) && !vm.devices->backing.store.sectors &&
           (!memory_binding.pt_active || !memory_binding.pt_active()) &&
           (!memory_binding.dma_active || !memory_binding.dma_active());
}

bool bound_can_retain(void *ctx, const firmware_memory *mem) {
    if (!ctx || ctx != memory_binding.vm)
        return false;
    const auto &vm = *static_cast<const firmware_vm *>(ctx);
    const auto h = live_host(vm);
    return syle_mach_active_profile()->warm_restart && memory_detached(h, vm, mem) &&
           (!memory_binding.quiesce_dma || memory_binding.quiesce_dma());
}

bool bound_quiescent(void *ctx, const firmware_memory *mem) {
    if (!ctx || ctx != memory_binding.vm)
        return false;
    const auto s = live_sync(*static_cast<const firmware_vm *>(ctx));
    const auto io = memory_sync(s);
    return syle_execution_quiescent(&io, ctx, mem);
}

bool bound_invalidate(void *ctx, const firmware_memory *mem, uint64_t root) {
    if (!ctx || ctx != memory_binding.vm)
        return false;
    const auto s = live_sync(*static_cast<const firmware_vm *>(ctx));
    return syle_machine_memory_invalidate(&s, ctx, mem, root);
}

}  // namespace

bool syle_machine_reserve_runtime(firmware_vm *vm, uint64_t profile, bool *retain, uint64_t *baseline,
                                  const syle_machine_reserve *o) {
    const auto &build = *syle_mach_active_profile();
    if (!vm || !o || o->memory_layout_size != sizeof *vm->memory || o->disk_layout_size != sizeof *vm->devices->disk ||
        !syle_firmware_work_idle(vm))
        return false;
    if (o->host_vcpus)
        vm->vcpu_count = o->host_vcpus;
    memory_binding = {vm, o->host, o->sync, o->pt_active, o->dma_active, o->quiesce_dma};
    const fwm_cpp_lifecycle_ops memory{vm, bound_can_release, bound_can_retain, bound_quiescent, bound_invalidate};
    const syle_firmware_reserve_ops projected{
        .runtime_smp = build.runtime_smp,
        .nested = build.nested_vmx,
        .retain = o->retain && build.warm_restart,
        .vcpu_default = o->vcpu_default,
        .capacity = o->vcpu_capacity,
        .nested_capacity = o->nested_capacity,
        .resources_ready = o->resources_ready,
        .memory = &memory,
        .create_devices = [](firmware_vm *target) {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
            auto *vmm = static_cast<syle::vmm *>(target->vmm_owner);
            firmware_vm_bind_devices(target, vmm ? vmm->create_devices() : nullptr);
#else
            firmware_vm_bind_devices(target, syle_vm_create_devices());
#endif
            return target->devices->state != nullptr;
        },
        .fresh = o->fresh,
        .display_reset = o->display_reset,
    };
    return syle_firmware_reserve(vm, profile, retain, baseline, &projected);
}

bool syle_machine_prepare_runtime(firmware_vm *raw, const syle_machine_assembly *ops) {
    auto &vm = *raw;
    const auto &o = *ops;
    const auto &h = o.host;
    const auto log = h.log;
    const auto number = h.number;
    syle_uefi_machine_config config{};
    if (h.memory_layout_size != sizeof *vm.memory || h.disk_layout_size != sizeof *vm.devices->disk ||
        !syle_uefi_machine_get_config(&config) || h.cpus != config.vcpu_count)
        return false;
#ifdef SYLE_NESTED_VMX
    for (unsigned i = 0; vm.nested_enabled && i < h.cpus; ++i) {
        auto &ctx = vm.nested[i];
        auto &cpu = i ? vm.aps[i - 1].execution : vm.bsp;
        ctx = {};
        ctx.vmcs.vmcs_region = ctx.vmcs.current = ctx.last_field = NVMX_NONE;
        ctx.vmcs.physical_bits = config.high_ram ? 36u : 32u;
        ctx.l1_mode = &cpu.mode;
        ctx.l1_native = &cpu.native;
        ctx.l1_state = &cpu.state;
        ctx.l1_ops = &cpu.state_ops;
        ctx.l1_page = i ? &vm.aps[i - 1].page : &h.bsp->vmcs.page;
        ctx.debug = &cpu.debug;
    }
    vm.nested_current = vm.nested;
    if (vm.nested_enabled && (!o.nested_bind || !o.nested_bind(vm.nested_engine, &vm.nested_ops)))
        return false;
#endif
    if (!syle::diag::start())
        return false;
    log("OVMF.CACHE_KVM nondefault_single_maintenance_fixture\n");
    log("OVMF.CLOCK_APIC begin NONDEFAULT timer32 IRQ experiment; host-tested ownership, native delivery unverified\n");
    if (!lvn_bind(&vm.bsp.native, &vm.bsp.state_ops)) {
        log("OVMF.CLOCK_APIC fail=native_bind\n");
        return false;
    }
    if (!lvs_init(&vm.bsp.state)) {
        log("OVMF.CLOCK_APIC fail=state_init\n");
        return false;
    }
    if (!h.resources_ready || !lvb_is_owner(h.bsp_backend) || !h.safe())
        return false;
    if (!o.cpu_init()) {
        log("OVMF.CLOCK_APIC fail=cpu_profile_host\n");
        return false;
    }
    // RAM can take longer than the maximum admitted clock sampling interval.
    if (!prepare_memory(vm, o, config)) {
        if (!o.retain) {
            log("OVMF.CLOCK_APIC fail=memory_prepare\n");
            auto *binding = static_cast<syle::mach::firmware_mem_binding *>(vm.memory_binding);
            if (!binding || !binding->close())
                h.fatal();
        }
        return false;
    }
    if (!bind_cpu(vm, vm.bsp, 0, h.bsp->vmcs.page, o))
        return false;
    auto *binding = static_cast<syle::mach::firmware_mem_binding *>(vm.memory_binding);
    if (!binding || !binding->publish())
        return false;
    if (o.mark_early)
        o.mark_early("ram_ready");
    lpic_init(&vm.devices->state->pic);
    auto &apic = vm.bsp.firmware_apic;
    if (!fag_init(&apic.device) || !o.clock_init(&vm)) {
        log("OVMF.CLOCK_APIC source_admission_failed\n");
        return false;
    }
    if (!flq_pic_quiet(&vm.devices->state->pic) || !fag_lint0_quiet_enable(&apic.device) ||
        !fag_lint1_quiet_enable(&apic.device))
        return false;
    fpp_features pm{};
    pm.pm.sci_control = true;
    if (config.profile.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC) {
        pm.pm.timer_irq = pm.pm.s5 = true;
        pm.absent_dword_port = 0x5658;
    }
    if (!fpp_init_features(&vm.devices->state->pci, apic.epoch, apic.reference, o.clock->max_gap, &pm))
        return false;
    log("[3/6] CLOCK: Host clock ready\n");
    log("[4/6] RAM: Allocating guest memory...\n");
    log("OVMF.CLOCK_APIC bindings ready\n");
    if (!attach_boot_storage(vm, o))
        return false;
    syle::diag::on_stage("passthrough_setup_done");
    if (!fvr_init(&vm.rom.vars, vm.memory)) {
        log("OVMF.CACHE_KVM fail=vars_ROM_contract\n");
        return false;
    }
    log("OVMF.CACHE_KVM vars_ROM_candidate="); number(vm.rom.vars.address);
    log(" original="); number(vm.rom.vars.original); log("\n");
#ifdef SYLE_FIRMWARE_CODE_ROM
    if (!fcode_init(&vm.rom.code, vm.memory)) {
        log("OVMF.CODE_ROM fail=contract\n");
        return false;
    }
    log("OVMF.CODE_ROM candidate="); number(vm.rom.code.address);
    log(" original="); number(vm.rom.code.original); log("\n");
#endif
    if (!fcr_init(&vm.devices->state->rtc, &vm.memory->layout, apic.epoch, apic.reference)) {
        log("OVMF.CLOCK_APIC fail=cmos_memory_layout\n");
        return false;
    }
    uint64_t bsp_borrowed_vmcs = 0;
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    if (auto *vmm = static_cast<syle::vmm *>(vm.vmm_owner)) {
        if (auto *bsp_vcpu = vmm->cpu(0u); bsp_vcpu && bsp_vcpu->has_hv_cpu()) {
            if (!syle_hv_session_refresh_host(h.bsp)) {
                log("FWH.OPEN_FAIL cr0="); number(h.bsp->host.cr0);
                log(" cr4="); number(h.bsp->host.cr4); log(" efer="); number(h.bsp->host.efer);
                log(" dr7="); number(h.bsp->host.dr7); log(" dbg="); number(h.bsp->host.debugctl); log("\n");
                return false;
            }
            const auto bst = bsp_vcpu->bind_pcpu(0u);
            if (bst == syle::hv_status::ok) {
                if (bsp_vcpu->pin_pcpu(true) != syle::hv_status::ok)
                    return false;
                bsp_borrowed_vmcs = bsp_vcpu->vmcs_pa();
            } else if (bst != syle::hv_status::unsupported) {
                return false;
            }
        }
    }
#endif
    const bool bsp_rebound =
        bsp_borrowed_vmcs ? fwh_rebind_borrowed_vmcs(h.bsp, vm.memory, h.rsp, h.rip, bsp_borrowed_vmcs)
                          : fwh_rebind_vmcs(h.bsp, vm.memory, h.rsp, h.rip);
    if (!bsp_rebound) {
        log("FWH.OPEN_FAIL cr0="); number(h.bsp->host.cr0);
        log(" cr4="); number(h.bsp->host.cr4); log(" efer="); number(h.bsp->host.efer);
        log(" dr7="); number(h.bsp->host.dr7); log(" dbg="); number(h.bsp->host.debugctl); log("\n");
        return false;
    }
#ifdef SYLE_HOST_PARALLEL
    if (o.open_lanes && !syle_hmp_open_lanes(h.cpus, h.log, h.number))
        return false;
#else
    if (o.open_lanes)
        return false;
#endif
    for (unsigned id = 1; id < h.cpus; ++id) {
        vm.selected_ap = id;
        const bool prepared = prepare_parked_ap(vm, id, o);
        vm.selected_ap = 1;
        if (!prepared)
            return false;
    }
    if (config.profile.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC) {
        for (unsigned id = 1; id < h.cpus; ++id) {
            vm.bsp.native.pmu_available &= vm.aps[id - 1].execution.native.pmu_available;
            vm.bsp.native.extra_cr4 &= vm.aps[id - 1].execution.native.extra_cr4;
        }
        for (unsigned id = 1; id < h.cpus; ++id) {
            vm.aps[id - 1].execution.native.pmu_available = vm.bsp.native.pmu_available;
            vm.aps[id - 1].execution.native.extra_cr4 = vm.bsp.native.extra_cr4;
        }
        log("WIN.CPU extra_cr4="); number(vm.bsp.native.extra_cr4); log("\n");
    }
    if (!syle_uefi_machine_assemble_platform(&vm.devices->state->firmware_config.stream, vm.memory->layout.ram.size,
                                              ffc_init_profile))
        return false;
    if (o.halt_supported) {
        uint64_t misc;
        if (!h.bsp_ops->read_msr(h.bsp_ops->context, 0x485, &misc))
            return false;
        const bool halt = (misc & 0x40u) != 0;
        *o.halt_supported = halt;
        log("OVMF.HLT capability misc="); number(misc); log(" supported="); number(halt); log("\n");
        if (!halt)
            return false;
    }
    uint64_t pin;
    if (!h.read(0x4000, &pin) || !fag_host_events_exit(pin))
        return false;
    log("OVMF.CLOCK_APIC host_external_nmi_exiting pin="); number(pin); log("\n");
    if (!binding || !binding->synchronize() || h.bsp->caps.timer_shift > 24)
        return false;
    for (unsigned i = 0; i < 15; ++i)
        vm.bsp.native.gpr[i] = h.bsp->plan.gpr[i];
    vm.bsp.mode = {};
    vm.bsp.mode.cr0 = 0x60000010;
    const uint64_t page = h.bsp->vmcs.page;
    if (!fdr_init(&vm.bsp.debug_read, page, page) ||
        !ftsc_init(&vm.tsc, page, apic.epoch, apic.clock.timer.origin, o.clock->max_gap, o.clock->properties.cpu))
        return false;
    vm.tsc.adjustable = config.tsc_sync;
    log("OVMF.TSC virtual_hz=10MHz boot_origin="); number(vm.tsc.origin);
    log(" epoch="); number(vm.tsc.epoch); log(" cpu="); number(vm.tsc.cpu); log("\n");
    syle::diag::on_stage("vm_ready");
    *o.observed = 0;
    log("M2 continuous runtime, 64 entries per management call\n");
    if (syle_mach_active_profile()->guest_smp) {
        for (unsigned id = 1; id < h.cpus; ++id) {
            log("FMG.AP parked vmcs="); number(vm.aps[id - 1].page);
            log(" ept="); number(vm.memory->eptp);
            log(" cpu="); number(id); log("\n");
        }
    }
    return true;
}

namespace {

constexpr uint64_t hash_origin = UINT64_C(1469598103934665603);
constexpr uint32_t snapshot_fields[] = {
    0x681e, 0x681c, 0x6820, 0x6800, 0x6802, 0x6804, 0x2806, 0x680e, 0x6810, 0x0802, 0x0804,
    0x4816, 0x4818, 0x4016, 0x4018, 0x401a, 0x4824, 0x4826, 0x4002, 0x401e, 0x201a,
};

struct digest {
    uint64_t value{hash_origin};

    template<class T> void add(const T &record) {
        value = syle_managed_hash(value, &record, sizeof record);
    }

    bool page(const firmware_memory &memory, uint64_t addr) {
        if (!fwm_owned_page(&memory, addr))
            return false;
        const auto *view = memory.owner.map(memory.owner.context, addr);
        if (!view)
            return false;
        value = syle_managed_hash(value, view, 4096);
        return true;
    }
};

}  // namespace

bool syle_machine_snapshot(const syle_machine_host *h, firmware_vm *vm, uint64_t *out) {
    // Diagnostic integrity digest, not a cryptographic claim. Capture only
    // stopped, owned backing; no event mutation or clock sampling.
    if (!out || !h->bsp->ready || !h->bsp->cpu.active || !vm->memory->prepared || !h->safe() ||
        lvn_armed_rip || (vm->bsp.legacy_pic.active && vm->bsp.legacy_pic.runtime.inflight) ||
        vm->bsp.irq_session.active_attempt)
        return false;
    uint64_t current;
    if (!h->current_vmcs(&current) || current != h->bsp->vmcs.page)
        return false;
    digest d;
    auto &mem = *vm->memory;
    auto &cpu = vm->bsp;
    auto &devices = *vm->devices->state;
    d.add(current);
    d.add(mem.eptp);
    for (auto field : snapshot_fields) {
        uint64_t v;
        if (!h->read(field, &v))
            return false;
        d.add(v);
    }
    d.add(cpu.native.gpr); d.add(cpu.native.resume); d.add(cpu.state.guest);
    for (auto ptr : mem.ram)
        if (!d.page(mem, ptr))
            return false;
    for (unsigned i = 0; i < mem.flash_pages; ++i)
        if (!d.page(mem, mem.flash[i]))
            return false;
    for (auto ptr : mem.tables)
        if (ptr && !d.page(mem, ptr))
            return false;
    const auto &profile = *syle_mach_active_profile();
#ifdef SYLE_FWM_EXTENDED_MEMORY
    if (profile.full_pc_acpi) {
        uint64_t pat;
        if (!h->read(0x2804, &pat))
            return false;
        d.add(cpu.native_paging); d.add(cpu.tpr); d.add(devices.ioapic); d.add(devices.ps2); d.add(pat);
        d.add(mem.win_msrs); d.add(vm->interrupts); d.add(cpu.native.guest_dr6);
    }
#endif
#ifdef SYLE_NESTED_VMX
    if (profile.nested_vmx) {
        d.add(vm->nested_enabled);
        for (unsigned i = 0; vm->nested_enabled && i < h->cpus; ++i) {
            const auto &n = vm->nested[i];
            d.add(n.vmcs); d.add(n.parked_vmcs); d.add(n.entry); d.add(n.cache);
#if NESTED_L1_CPUS > 2
            d.add(n.pause_backoff);
#endif
        }
    }
#endif
    if (profile.guest_smp) {
        d.add(vm->smp); d.add(vm->aps);
        if (profile.runtime_smp)
            d.add(vm->bsp_halted);
        for (unsigned id = 1; id < h->cpus; ++id) {
            const auto page = vm->aps[id - 1].page;
            vm->selected_ap = id;
            bool ok = page && h->switch_vmcs(h->bsp->vmcs.page, page);
            if (ok) {
                for (unsigned i = 0; i < h->bsp->plan.count; ++i) {
                    uint64_t value;
                    if (!h->read(h->bsp->plan.fields[i].encoding, &value)) {
                        ok = false;
                        break;
                    }
                    d.add(value);
                }
                if (!h->switch_vmcs(page, h->bsp->vmcs.page)) {
                    h->fatal();
                    vm->selected_ap = 1;
                    return false;
                }
            }
            vm->selected_ap = 1;
            if (!ok)
                return false;
        }
    }
    if (profile.guest_smp || profile.full_pc_acpi) {
        d.add(devices.hpet); d.add(devices.hpet_delivery); d.add(devices.hpet_access);
    }
    d.add(vm->rom); d.add(cpu.apic_accessed); d.add(cpu.apic_svr_dirty); d.add(cpu.tpm_absent);
    d.add(cpu.cache); d.add(cpu.cache_attempted); d.add(devices.disk_access); d.add(devices.block_work);
    d.add(vm->platform_control); d.add(devices.console); d.add(devices.post); d.add(cpu.microcode);
    d.add(vm->paging_policy); d.add(vm->startup_paging_policy); d.add(cpu.mode); d.add(cpu.lapic);
    d.add(cpu.event_commit); d.add(cpu.irq_session); d.add(cpu.irq_window); d.add(cpu.halt); d.add(cpu.pause);
    d.add(cpu.firmware_apic); d.add(vm->tsc); d.add(devices.pci); d.add(devices.rtc);
    d.add(devices.firmware_config); d.add(cpu.debug_read); d.add(*vm->devices->disk); d.add(devices.legacy);
    d.add(devices.legacy_ready); d.add(cpu.legacy_pic); d.add(cpu.gp); d.add(cpu.gp_history);
    d.add(cpu.debug_pf); d.add(devices.pit2); d.add(devices.pit2_ready); d.add(cpu.debug);
    *out = d.value;
    return true;
}

void syle_machine_fresh_domain(firmware_vm *vm, bool retain) {
    auto &dev = *vm->devices;
    auto &s = *dev.state;
    const auto &profile = *syle_mach_active_profile();
    // Preserve persistent storage and backing only on the admitted warm path.
    if (!retain) {
        __builtin_memset(vm->memory, 0, sizeof *vm->memory);
        dev.backing.store = {};
    }
    if (profile.guest_smp || profile.full_pc_acpi) {
        s.hpet_delivery = {};
        s.hpet_access = {};
        hpet_init(&s.hpet, profile.full_pc_acpi);
    }
    vm->trace_quiet = false;
    vm->rom = {};
    vm->bsp = {};
    s.pci = {};
    s.rtc = {};
    s.rtc_access = {};
    s.firmware_config = {};
    s.pic = {};
    vm->tsc = {};
    s.console = {};
    *dev.disk = {};
    dev.disk_ram = {};
    s.pit2 = {};
    s.pit2_ready = false;
    s.legacy = {};
    s.legacy_ready = false;
    s.post = {};
    vm->platform_control = {};
    s.block_work = {};
    s.disk_access = {};
    firmware_control_reset_io(&vm->control);
}

bool syle_machine_memory_invalidate(const syle_machine_sync *s, void *ctx, const firmware_memory *mem, uint64_t root) {
    const auto io = memory_sync(*s);
    return syle_execution_quiescent(&io, ctx, mem) && root == io.eptp && syle::hv_runtime::invalidate_root(root);
}

namespace {

class host_scope final {
    public:
        explicit host_scope(const syle_machine_control &o) : _ops(o), _held(o.enter(&_saved)) {}
        ~host_scope() {
            if (_held)
                _ops.leave(&_saved);
        }
        bool held() const { return _held; }
        host_scope(const host_scope &) = delete;
        host_scope &operator=(const host_scope &) = delete;
    private:
        const syle_machine_control &_ops;
        host_context _saved{};
        bool _held;
};

}  // namespace

int syle_machine_create(const syle_machine_control *o, uint64_t profile) {
    host_scope scope(*o);
    return scope.held() ? syle_uefi_control_prepare(o->io, profile) : 1;
}

int syle_machine_start(const syle_machine_control *o, syle_firmware_start_state *state,
                        const syle_firmware_start_io *ops) {
    bool restart = false;
    int result;
    {
        host_scope scope(*o);
        if (!scope.held())
            return 1;
        result = syle_firmware_start(o->vm, state, ops, &restart);
        if (!restart && !o->clean(o->vm)) {
            o->fatal();
            return 1;
        }
    }
    if (!restart)
        return result;
    if (!o->warm || !syle_mach_active_profile()->warm_restart)
        return 1;
    const uint64_t profile = o->vm->nested_enabled ? SYLE_GUEST_NESTED_BOOT_PROFILE : SYLE_GUEST_BOOT_PROFILE;
    *o->warm = true;
    result = syle_machine_release(o) || syle_machine_create(o, profile);
    *o->warm = false;
    return result;
}

int syle_machine_stop(const syle_machine_control *o) {
    host_scope scope(*o);
    if (!scope.held())
        return 1;
    if (!o->clean(o->vm)) {
        o->fatal();
        return 1;
    }
    return syle_uefi_control_stop(o->io);
}

int syle_machine_release(const syle_machine_control *o) {
    host_scope scope(*o);
    if (!scope.held())
        return 1;
    if (!o->clean(o->vm)) {
        o->fatal();
        return 1;
    }
    auto &vm = *o->vm;
    const auto &release = *o->release;
    const auto phase = syle_firmware_release_prepare(&vm, &release);
    if (phase != SYLE_FIRMWARE_RELEASE_READY)
        return phase == SYLE_FIRMWARE_RELEASE_IDLE ? 0 : 1;
    if (!o->detach_execution(&vm) || !syle_firmware_work_idle(&vm))
        return 1;
    vfr_abort(&vm.devices->disk_ram);
    if (vm.devices->state)
        vm.devices->state->disk_attached = false;
    const auto *disk = vm.devices->disk;
#ifdef SYLE_FIRMWARE_PERSISTENT
    const uint64_t reads = disk ? disk->reads : 0, writes = disk ? disk->writes : 0, flushes = disk ? disk->flushes : 0;
#else
    (void)disk;
    const uint64_t reads = 0, writes = 0, flushes = 0;
#endif
    const auto final = syle_firmware_release_finish(&vm, &release);
    if (final != SYLE_FIRMWARE_RELEASE_READY)
        return final == SYLE_FIRMWARE_RELEASE_IDLE ? 0 : 1;
    o->released(&vm, reads, writes, flushes);
    syle_uefi_control_retire(o->io);
    return 0;
}

int syle_machine_power_menu_key(const syle_machine_control *o, uint8_t (*ps2_in)(uint16_t), bool *mouse_down) {
    if (!syle_mach_active_profile()->s5_menu || !ps2_in || !mouse_down)
        return -1;
    const uint8_t status = ps2_in(0x64);
    if (status != 0xff && (status & 1)) {
        const uint8_t code = ps2_in(0x60);
        if (!(status & 0xe0) && (code == 0x1c || code == 0x02))
            return '1';
    }
    if (!host_pointer_present())
        return -1;
    host_pointer_sample sample{};
    {
        host_scope scope(*o);
        if (!scope.held() || !host_pointer_read(&sample))
            return -1;
    }
    const bool down = (sample.buttons & 1) != 0, pressed = down && !*mouse_down;
    *mouse_down = down;
    return pressed ? '1' : -1;
}

bool syle_machine_detach_execution(const syle_machine_detach_ops *ops) {
    if (!ops || !ops->vm || !ops->release_bsp_vmcs)
        return false;
    if (ops->vcpu_count > 1u &&
        (!ops->vm->aps || !ops->release_aps_host || !ops->reset_smp_state))
        return false;
    if (ops->report_smp_clock)
        ops->report_smp_clock(ops->ctx);
    if (ops->report_l1_latency)
        ops->report_l1_latency(ops->ctx);
    if (ops->drop_nested)
        ops->drop_nested(ops->ctx);
    if (ops->release_aps_host && !ops->release_aps_host(ops->ctx))
        return false;
    for (unsigned id = 1u; id < ops->vcpu_count; ++id) {
        if (ops->release_ap_tpr && !ops->release_ap_tpr(ops->ctx, id))
            return false;
        if (!close_vcpu(*ops->vm, id, &ops->vm->aps[id - 1].execution.state))
            return false;
        ops->vm->aps[id - 1] = {};
    }
    if (ops->reset_smp_state)
        ops->reset_smp_state(ops->ctx);
    if (ops->stop_fast_reference && !ops->stop_fast_reference(ops->ctx))
        return false;
    if (!ops->release_bsp_vmcs(ops->ctx))
        return false;
    if (!close_vcpu(*ops->vm, 0u, &ops->vm->bsp.state))
        return false;
    if (ops->release_msr_lists && !ops->release_msr_lists(ops->ctx))
        return false;
    if (ops->release_bsp_tpr && !ops->release_bsp_tpr(ops->ctx))
        return false;
    if (ops->revoke_graphics)
        ops->revoke_graphics(ops->ctx);
    return true;
}

bool syle_machine_platform_poweroff(const syle_machine_poweroff_ops *ops) {
    if (!ops || !ops->output_mode || !ops->log || !ops->is_kvm_env || !ops->reboot_cf9)
        return false;
    if (ops->persistent_storage &&
        (!ops->log_pci_pt_status || !ops->flush_backing || !ops->quiesce_restart ||
         !ops->log_checkpoint || !ops->pci_pt_shutdown))
        return false;
    ops->output_mode(0u);
    ops->log("\nWIN.ACPI_S5_SHUTDOWN flushing storage and logs...\n");
    if (ops->persistent_storage) {
        ops->log_pci_pt_status();
        if (!ops->flush_backing(ops->ctx) || !ops->quiesce_restart())
            return false;
        ops->log_checkpoint();
        if (!ops->pci_pt_shutdown())
            return false;
    }
    if (!ops->is_kvm_env()) {
        ops->log("WIN.ACPI_S5_SHUTDOWN bare-metal reboot via 0xCF9...\n");
        ops->reboot_cf9();
    }
    return false;
}

extern "C" void *syle_vmm_cpu_hvcpu(void *vmm_owner, unsigned id) {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    auto *vmm = static_cast<syle::vmm *>(vmm_owner);
    if (!vmm)
        return nullptr;
    auto *vc = vmm->cpu(id);
    return vc ? static_cast<void *>(vc->hv_cpu()) : nullptr;
#else
    (void)vmm_owner;
    (void)id;
    return nullptr;
#endif
}
