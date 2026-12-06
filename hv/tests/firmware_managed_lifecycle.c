#include "../../hvpp/mach/firmware_start.h"
#include "../mach_profile.h"
#include "firmware_vm_fixture.h"
#include "../core/firmware_host_pool.h"
#include "../../hvpp/mach/mach_mem_api.h"
#include "../../hvpp/mach/umach.h"
#include "../../hvpp/vm/run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The firmware handlers are production code. The C coordinator API and
 * hardware I/O below are boundary doubles: no guest, VMX, or native I/O. */
VM_TEST_FIXTURE(firmware_vm,0);
static struct firmware_host_pool host_pool;
static struct vm_device_state devices;

struct host_context { bool entered; };
static bool machine_configured, machine_faulted;
static unsigned configurations, rounds, quiesces, resume_logs, fmg_observed;
static bool fail_round, fail_stop_flush;
static unsigned machine_flushes, backing_flushes;
static bool (*machine_flush)(void *);
static bool (*machine_quiesce_all)(void *);

bool syle_vm_unbind_devices(void) { return true; }
bool syle_uefi_machine_is_configured(void) { return machine_configured; }
bool syle_uefi_machine_is_faulted(void) { return machine_faulted; }

static bool safe(void) { return true; }
static void fatal(void) { assert(!"unexpected hardware failure"); }
static struct host_context fmg_enter(void) { return (struct host_context){true}; }
static void fmg_leave(struct host_context *saved) { assert(saved->entered); }

static void log_text(const char *text) {
    if (!strncmp(text, "FMG.RESUME ", sizeof("FMG.RESUME ") - 1))
        ++resume_logs;
}

static void log_hex(uint64_t value) { (void)value; }
static int fmg_failed_step(struct firmware_vm *vm, unsigned line) {
    (void)line;
    vm->control.failed = true;
    return 1;
}

static bool fmg_snapshot(struct firmware_vm *vm, uint64_t *out) {
    assert(vm == &firmware_vm);
    *out = vm->control.generation * UINT64_C(0x100000000) + fmg_observed;
    return true;
}

bool fwm_cpp_synchronize(struct firmware_memory *memory) { return memory == firmware_vm.memory; }
bool fwm_cpp_can_enter(const struct firmware_memory *memory) { return memory == firmware_vm.memory; }

bool syle_uefi_machine_configure(const struct syle_uefi_machine_config *cfg,
                                 void *ctx, bool (*quiesce)(void *),
                                 bool (*flush_storage)(void *), bool (*release)(void *)) {
    assert(ctx == &firmware_vm && quiesce && flush_storage && release);
    assert(cfg && cfg->generation == firmware_vm.control.generation);
#ifdef SYLE_GUEST_SMP
    assert(cfg->vcpu_count == FW_CPU_COUNT);
#else
    assert(cfg->vcpu_count == 1u);
#endif
#ifdef SYLE_WINDOWS_GUEST
    assert(cfg->profile.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC && cfg->allow_warm_reset);
#else
    assert(cfg->profile.acpi_profile == SYLE_ACPI_PROFILE_MINIMAL && !cfg->allow_warm_reset);
#endif
    assert(!cfg->nested_enabled && !cfg->passthrough_enabled);
    assert(!machine_configured && !machine_faulted);
    machine_flush = flush_storage;
    machine_quiesce_all = quiesce;
    ++configurations;
    machine_configured = true;
    return true;
}

bool syle_uefi_machine_flush_storage(void) {
    assert(machine_configured && !machine_faulted && machine_flush);
    ++machine_flushes;
    if (machine_flush(&firmware_vm))
        return true;
    machine_faulted = true;
    return false;
}

bool syle_uefi_machine_quiesce(void) {
    assert(machine_configured && !machine_faulted && machine_quiesce_all);
    ++quiesces;
    if (machine_quiesce_all(&firmware_vm))
        return true;
    machine_faulted = true;
    return false;
}

#ifdef SYLE_BOOT_PERF
static bool s5_next, fail_flush, fail_ps2, first_checkpoint_busy;
static bool win_restart_host, win_warm_restart, menu_mouse_down;
static unsigned services, fail_service_at, warm_releases, warm_prepares;

static bool pci_pt_quiesce_restart(void) { return true; }
static void firmware_display_revoke(void) {}
void log_output_mode(unsigned mode) { (void)mode; }
static void host_log_checkpoint(void) {}
static void perf_usb_commands(void) {}
static void perf_poll(void) {}
static uint8_t win_ps2_in(uint16_t port) { assert(port == 0x64); return fail_ps2 ? 0 : 0xff; }
static bool win_ps2_out(uint16_t port, uint8_t value) {
    assert(port == 0x60 || port == 0x64);
    return !(fail_ps2 && port == 0x60 && value == 0xf4);
}

static bool persistent_service(struct firmware_vm *vm) {
    assert(vm == &firmware_vm && vm->devices->state == &devices);
    return ++services != fail_service_at;
}

static bool persistent_busy(const struct firmware_vm *vm) {
    assert(vm == &firmware_vm);
    return first_checkpoint_busy && services == 1;
}

static bool persistent_drain(struct firmware_vm *vm) {
    assert(vm == &firmware_vm);
    return true;
}
#else
static bool fail_display, fail_final_display;
static unsigned final_frames;

static bool firmware_display_present(struct firmware_memory *memory, const struct frfb_state *state,
                                     uint64_t reference, bool force) {
    assert(memory == firmware_vm.memory && state == &devices.firmware_config.graphics);
    (void)reference;
    if (force) {
        ++final_frames;
        return !fail_final_display;
    }
    return !fail_display;
}
#endif

static bool flush(void *context) {
    assert(context == &firmware_vm);
    ++backing_flushes;
    if (fail_stop_flush)
        return false;
#ifdef SYLE_BOOT_PERF
    return !fail_flush;
#else
    return true;
#endif
}

bool syle_vm_run(void *vm, struct vm_run_result *result) {
    assert(vm == &syle_uefi_control_provider()->round && result && machine_configured && !machine_faulted);
    ++rounds;
    if (fail_round)
        return false;
    ++fmg_observed;
#ifdef SYLE_BOOT_PERF
    if (s5_next)
        devices.pci.pm.poweroff = true;
#endif
    *result = (struct vm_run_result){VM_ROUND_CONTINUE, 1};
    return true;
}

static void fresh_generation(uint64_t generation, bool usb) {
    /* Do not reset the extracted handler's statics here. */
    vm_test_reset(&firmware_vm,0);
    memset(&devices, 0, sizeof devices);
    machine_configured = machine_faulted = false;
    machine_flush = NULL;
    machine_quiesce_all = NULL;
    firmware_vm.control.generation = generation;
    firmware_vm.control.prepared = true;
    firmware_vm.devices->state = &devices;
    firmware_vm.devices->backing.usb = usb;
    firmware_vm.devices->backing.store.ctx = &firmware_vm;
    firmware_vm.devices->backing.store.flush = flush;
}

#ifdef SYLE_BOOT_PERF
static int fmg_release(void *ctx) {
    assert(ctx == &firmware_vm && win_warm_restart);
    ++warm_releases;
    return 0;
}

static int fmg_prepare(void *ctx, uint64_t profile) {
    assert(ctx == &firmware_vm && win_warm_restart && profile == SYLE_GUEST_BOOT_PROFILE);
    ++warm_prepares;
    fresh_generation(firmware_vm.control.generation + 1, firmware_vm.devices->backing.usb);
    return 0;
}
#endif

static bool fmg_uefi_quiesce_all(void *ctx){
 return syle_firmware_quiesce(ctx,
#ifdef SYLE_NESTED_VMX
  nested_drop_all,
#else
  NULL,
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
  firmware_display_present
#else
  NULL
#endif
 );
}
static bool fmg_uefi_flush_storage(void *ctx){return syle_firmware_flush(ctx);}
static void fmg_uefi_clear_devices(struct firmware_vm *vm){firmware_vm_bind_devices(vm,NULL);}
static bool fmg_uefi_release_all(void *ctx){
 return syle_firmware_unbind_devices(ctx,syle_vm_unbind_devices,fmg_uefi_clear_devices);
}
static void fmg_uefi_profile(void *ctx,struct syle_uefi_control_profile *profile){
 struct firmware_vm *vm=ctx;
 (void)vm;
 const struct syle_mach_profile *build=syle_mach_active_profile();
 const struct syle_uefi_machine_config cfg={
  .profile={.acpi_profile=build->full_pc_acpi?SYLE_ACPI_PROFILE_FULL_PC:SYLE_ACPI_PROFILE_MINIMAL},
  /* Match the previous fw_cfg count: UP is 1, SMP follows the active profile. */
#ifdef SYLE_GUEST_SMP
  .vcpu_count=FW_CPU_COUNT,
#else
  .vcpu_count=1u,
#endif
#ifdef SYLE_NESTED_VMX
  .nested_enabled=vm->nested_enabled,
#endif
  .passthrough_enabled=build->passthrough_default,.allow_warm_reset=build->warm_restart,
  .storage_backend=SYLE_STORAGE_LEGACY_VIRTIO,
 };
 profile->machine=cfg;
#ifdef SYLE_HOST_PARALLEL
 profile->lane_count=1+HOST_AP_LIMIT;
#else
 profile->lane_count=1;
#endif
}
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
static void fmg_reboot_host(void){
 host_log_checkpoint();
 fatal();
}
#endif
#ifdef SYLE_RUNTIME_SMP
static unsigned fmg_halted_aps(const struct firmware_vm *vm,unsigned count){
 unsigned halted=0;
 for(unsigned i=0;i+1<count;i++){
  const struct firmware_ap_cpu *ap=&vm->aps[i];
  if(ap->starts&&ap->last_reason==12&&!ap->initialized&&!ap->runnable&&!ap->halt_if)halted++;
 }
 return halted;
}
#endif
static int fmg_start(void *ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();
 static struct syle_firmware_start_state state;
 const struct syle_firmware_start_io ops={
  .safe=safe,.log=log_text,.hex=log_hex,.failed=fmg_failed_step,
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  .power_menu=true,.restart_host=win_restart_host,.mouse_down=&menu_mouse_down,
  .quiesce_restart=pci_pt_quiesce_restart,.display_revoke=firmware_display_revoke,
  .output_mode=log_output_mode,.ps2_in=win_ps2_in,.ps2_out=win_ps2_out,.reboot_host=fmg_reboot_host,
#ifdef SYLE_BOOT_PERF
  .boot_perf=true,.service=persistent_service,.busy=persistent_busy,.usb_commands=perf_usb_commands,
#endif
#endif
#ifdef SYLE_RUNTIME_SMP
  .runtime_smp=true,.vcpu_count=FW_CPU_COUNT,.halted_aps=fmg_halted_aps,
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
  .display=firmware_display_present,
#endif
#ifdef SYLE_BOOT_PERF
  .poll=perf_poll,
#endif
 };
 bool restart;
 int result=syle_firmware_start(vm,&state,&ops,&restart);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(restart){
  uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
  if(vm->nested_enabled)profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
  fmg_leave(&saved);
  win_warm_restart=true;
  result=fmg_release(ctx)||fmg_prepare(ctx,profile);
  win_warm_restart=false;
  return result;
 }
#endif
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 fmg_leave(&saved);
 return result;
}
static bool fmg_stop_drain(void *ctx){
#ifdef SYLE_BOOT_PERF
 return persistent_drain(ctx);
#else
 (void)ctx;return true;
#endif
}
static bool fmg_stop_snapshot(void *ctx,uint64_t *out){return fmg_snapshot(ctx,out);}
static uint64_t fmg_exit_count(void *ctx){(void)ctx;return fmg_observed;}
static void fmg_stopped(void *ctx){
 const struct firmware_vm *vm=ctx;
 log_text("FMG.STOP generation=");log_hex(vm->control.generation);log_text(" entries=");log_hex(fmg_observed);log_text(" state_hash=");log_hex(vm->control.stop_hash);log_text(" running=0 retained=1\n");
}
static int fmg_stop(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 int result=syle_uefi_control_stop(syle_uefi_control_provider());
 fmg_leave(&saved);return result;
}


static void report_failure(void *ctx, unsigned line) { (void)fmg_failed_step(ctx, line); }
struct syle_uefi_control_io *syle_uefi_control_provider(void) {
    static struct syle_uefi_control_io io = {
        .ctx = &firmware_vm, .state = &firmware_vm.control,
        .profile = fmg_uefi_profile, .quiesce = fmg_uefi_quiesce_all, .flush = fmg_uefi_flush_storage,
        .release_devices = fmg_uefi_release_all, .drain = fmg_stop_drain, .snapshot = fmg_stop_snapshot,
        .entries = fmg_exit_count, .stopped = fmg_stopped, .failure = report_failure,
    };
    return &io;
}

static void start_and_stop(void) {
    assert(!fmg_start(&firmware_vm));
    assert(!fmg_stop(&firmware_vm));
    assert(machine_flushes == 1 && backing_flushes == 1);
    assert(firmware_vm.control.paused && !firmware_vm.control.running &&
           machine_configured && !machine_faulted && quiesces == 1);
}

#ifndef SYLE_BOOT_PERF
static void test_serial(const char *name) {
    fresh_generation(1, false);
    if (!strcmp(name, "stop-before-start")) {
        assert(!fmg_stop(&firmware_vm));
        assert(!machine_configured && !machine_flushes && backing_flushes == 1 && !quiesces && final_frames == 1);
        return;
    }
    if (!strcmp(name, "stop-flush-failed")) {
        firmware_vm.vcpu_count = 2;
        assert(!fmg_start(&firmware_vm));
        fail_stop_flush = true;
        assert(fmg_stop(&firmware_vm) && firmware_vm.control.failed && !firmware_vm.control.paused);
        assert(machine_flushes == 1 && backing_flushes == 1 && quiesces == 1 && final_frames == 1);
        assert(machine_faulted && firmware_vm.control.stop_hash == 0);
        return;
    }
    if (!strcmp(name, "start-after-create")) {
        assert(syle_uefi_control_configure(syle_uefi_control_provider()));
        assert(machine_configured && !machine_faulted && configurations == 1 && !rounds);
        assert(!fmg_start(&firmware_vm) && configurations == 1 && rounds == 1);
        assert(!fmg_stop(&firmware_vm) && machine_configured && !machine_faulted && quiesces == 1);
        return;
    }
    if (!strcmp(name, "stop-quiesce-failed")) {
        assert(!fmg_start(&firmware_vm));
        fail_final_display = true;
        assert(fmg_stop(&firmware_vm) && firmware_vm.control.failed && !firmware_vm.control.paused);
        assert(machine_faulted && quiesces == 1 && final_frames == 1);
        assert(!machine_flushes && !backing_flushes && firmware_vm.control.stop_hash == 0);
        return;
    }
    start_and_stop();
    assert(final_frames == 1);
    machine_faulted = !strcmp(name, "resume-machine-fault");
    fail_round = !strcmp(name, "round-failed");
    fail_display = !strcmp(name, "graphics-failed");
    if (machine_faulted || fail_round || fail_display) {
        assert(fmg_start(&firmware_vm) && firmware_vm.control.failed && firmware_vm.control.paused);
        assert(resume_logs == 0 && rounds == (machine_faulted ? 1u : 2u));
        return;
    }
    assert(!strcmp(name, "normal"));
    assert(!fmg_start(&firmware_vm) && !fmg_start(&firmware_vm));
    assert(configurations == 1 && rounds == 3 && resume_logs == 1);
    assert(firmware_vm.control.running && !firmware_vm.control.paused);
}
#else
static void test_windows(const char *name) {
    const bool sync = !strcmp(name, "sync-s5") || !strcmp(name, "flush-failed");
    const bool stop_mid = !strcmp(name, "stop-busy") || !strcmp(name, "stop-checkpoint");
    const bool service_failed = !strcmp(name, "service-failed");
    const bool ps2_failed = !strcmp(name, "ps2-failed");
    assert(sync || stop_mid || service_failed || ps2_failed || !strcmp(name, "busy") ||
           !strcmp(name, "checkpoint"));
    fresh_generation(1, !sync);
    start_and_stop();

    s5_next = true;
    if (sync) {
        fail_flush = !strcmp(name, "flush-failed");
        if (fail_flush) {
            assert(fmg_start(&firmware_vm) == 1 && firmware_vm.control.failed);
            assert(firmware_vm.control.paused && resume_logs == 0);
            return;
        }
        assert(fmg_start(&firmware_vm) == SYLE_GUEST_POWERED_OFF);
    } else {
        first_checkpoint_busy = strcmp(name, "stop-checkpoint") && strcmp(name, "checkpoint");
        assert(!fmg_start(&firmware_vm) && services == 1 && resume_logs == 0);
        assert(!firmware_vm.control.paused && firmware_vm.control.running && machine_configured && !machine_faulted);
        if (stop_mid) {
            assert(!fmg_stop(&firmware_vm) && quiesces == 2 && machine_configured && !machine_faulted);
            assert(firmware_vm.control.paused && !firmware_vm.control.running && resume_logs == 0);
        }
        if (service_failed) {
            fail_service_at = 2;
            assert(fmg_start(&firmware_vm) == 1 && services == 2);
        } else {
            if (first_checkpoint_busy)
                assert(!fmg_start(&firmware_vm) && services == 2 && resume_logs == 0);
            fail_ps2 = ps2_failed;
            const int expected = ps2_failed ? 1 : SYLE_GUEST_POWERED_OFF;
            assert(fmg_start(&firmware_vm) == expected && services == (first_checkpoint_busy ? 3u : 2u));
        }
        if (service_failed || ps2_failed) {
            assert(firmware_vm.control.failed && resume_logs == 0);
            // Model destroy/recreate without resetting the production statics.
            fresh_generation(2, true);
            fail_service_at = 0;
            fail_ps2 = false;
            s5_next = true;
            assert(!fmg_start(&firmware_vm) && resume_logs == 0);
            assert(fmg_start(&firmware_vm) == SYLE_GUEST_POWERED_OFF);
            assert(resume_logs == 0);
            return;
        }
    }
    assert(resume_logs == 1 && configurations == 1 && rounds == 2);
    assert(!firmware_vm.control.paused && !firmware_vm.control.running);
    assert(warm_releases == 0 && warm_prepares == 0);
    assert(!fmg_start(&firmware_vm));
    assert(warm_releases == 1 && warm_prepares == 1 && resume_logs == 1);
}
#endif

int main(int argc, char **argv) {
    assert(argc == 2);
#ifdef SYLE_BOOT_PERF
    test_windows(argv[1]);
#else
    test_serial(argv[1]);
#endif
    printf("firmware managed lifecycle: %s PASS (host only)\n", argv[1]);
    return 0;
}
