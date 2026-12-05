#include "../core/firmware_vm.h"
#include "../core/firmware_host_pool.h"
#include "../../hvpp/boot/firmware_memory_api.h"
#include "../../hvpp/boot/uefi_machine.h"
#include "../../hvpp/vm/run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The firmware handlers are production code. The C coordinator API and
 * hardware I/O below are boundary doubles: no guest, VMX, or native I/O. */
static struct firmware_vm firmware_vm;
static struct firmware_host_pool host_pool;
static struct vm_device_state devices;

struct host_context { bool entered; };
enum machine_phase { machine_empty, machine_configured, machine_running, machine_quiesced, machine_faulted };
static enum machine_phase phase;
static unsigned configurations, rounds, quiesces, resume_logs, fmg_observed;
static bool fail_start, fail_round, fail_stop_flush;
static unsigned machine_flushes, backing_flushes;
static bool (*machine_flush)(void *);
static bool (*machine_quiesce_all)(void *);
static bool (*run_round)(void *, int *);

bool syle_vm_unbind_devices(void) { return true; }

enum syle_uefi_machine_phase syle_uefi_machine_get_phase(void) {
    switch (phase) {
        case machine_configured: return SYLE_UEFI_PHASE_CONFIGURED;
        case machine_running: return SYLE_UEFI_PHASE_RUNNING;
        case machine_quiesced: return SYLE_UEFI_PHASE_QUIESCED;
        case machine_faulted: return SYLE_UEFI_PHASE_FAULTED;
        default: return SYLE_UEFI_PHASE_IDLE;
    }
}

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

bool fwm_cpp_synchronize(struct firmware_memory *memory) { return memory == &firmware_vm.memory; }
bool fwm_cpp_can_enter(const struct firmware_memory *memory) { return memory == &firmware_vm.memory; }

bool syle_uefi_machine_configure_ex(const struct syle_uefi_machine_config *cfg,
                                    void *ctx, bool (*run)(void *, int *), bool (*quiesce)(void *),
                                    bool (*flush_storage)(void *), bool (*release)(void *)) {
    assert(ctx == &firmware_vm && run && quiesce && flush_storage && release);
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
    assert(phase == machine_empty);
    run_round = run;
    machine_flush = flush_storage;
    machine_quiesce_all = quiesce;
    ++configurations;
    phase = machine_configured;
    return true;
}

bool syle_uefi_machine_flush_storage(void) {
    assert(phase == machine_quiesced && machine_flush);
    ++machine_flushes;
    if (machine_flush(&firmware_vm))
        return true;
    phase = machine_faulted;
    return false;
}

bool syle_uefi_machine_start(void) {
    if (fail_start || (phase != machine_configured && phase != machine_quiesced))
        return false;
    phase = machine_running;
    return true;
}

bool syle_uefi_machine_quiesce(void) {
    assert(phase == machine_running && machine_quiesce_all);
    ++quiesces;
    if (!machine_quiesce_all(&firmware_vm)) {
        phase = machine_faulted;
        return false;
    }
    phase = machine_quiesced;
    return true;
}

int syle_uefi_machine_step(uint32_t cpu) {
    assert(cpu == 0 && phase == machine_running && run_round);
    ++rounds;
    int status = SYLE_UEFI_STEP_FAULTED;
    return run_round(&firmware_vm, &status) ? status : SYLE_UEFI_STEP_FAULTED;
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
static unsigned win_ps2_in(unsigned port) { assert(port == 0x64); return fail_ps2 ? 0 : 0xff; }
static bool win_ps2_out(unsigned port, unsigned value) {
    assert(port == 0x60 || port == 0x64);
    return !(fail_ps2 && port == 0x60 && value == 0xf4);
}

static bool persistent_service(struct firmware_vm *vm) {
    assert(vm == &firmware_vm && vm->devices.state == &devices);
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
    assert(memory == &firmware_vm.memory && state == &devices.firmware_config.graphics);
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
    assert(vm == &firmware_vm && result);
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
    memset(&firmware_vm, 0, sizeof firmware_vm);
    memset(&devices, 0, sizeof devices);
    phase = machine_empty;
    run_round = NULL;
    machine_flush = NULL;
    machine_quiesce_all = NULL;
    firmware_vm.control.generation = generation;
    firmware_vm.control.prepared = true;
    firmware_vm.devices.state = &devices;
    firmware_vm.devices.backing.usb = usb;
    firmware_vm.devices.backing.store.ctx = &firmware_vm;
    firmware_vm.devices.backing.store.flush = flush;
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
    fresh_generation(firmware_vm.control.generation + 1, firmware_vm.devices.backing.usb);
    return 0;
}
#endif

#include "managed_start_stop.inc"

static void start_and_stop(void) {
    assert(!fmg_start(&firmware_vm));
    assert(!fmg_stop(&firmware_vm));
    assert(machine_flushes == 1 && backing_flushes == 1);
    assert(firmware_vm.control.paused && !firmware_vm.control.running &&
           phase == machine_quiesced && quiesces == 1);
}

#ifndef SYLE_BOOT_PERF
static void test_serial(const char *name) {
    fresh_generation(1, false);
    if (!strcmp(name, "stop-before-start")) {
        assert(!fmg_stop(&firmware_vm));
        assert(phase == machine_empty && !machine_flushes && backing_flushes == 1 && !quiesces && final_frames == 1);
        return;
    }
    if (!strcmp(name, "stop-flush-failed")) {
        firmware_vm.vcpu_count = 2;
        assert(!fmg_start(&firmware_vm));
        fail_stop_flush = true;
        assert(fmg_stop(&firmware_vm) && firmware_vm.control.failed && !firmware_vm.control.paused);
        assert(machine_flushes == 1 && backing_flushes == 1 && quiesces == 1 && final_frames == 1);
        assert(phase == machine_faulted && firmware_vm.control.stop_hash == 0);
        return;
    }
    if (!strcmp(name, "start-after-create")) {
        assert(fmg_uefi_configure_machine(&firmware_vm));
        assert(phase == machine_configured && configurations == 1 && !rounds);
        assert(!fmg_start(&firmware_vm) && configurations == 1 && rounds == 1);
        assert(!fmg_stop(&firmware_vm) && phase == machine_quiesced && quiesces == 1);
        return;
    }
    if (!strcmp(name, "stop-quiesce-failed")) {
        assert(!fmg_start(&firmware_vm));
        fail_final_display = true;
        assert(fmg_stop(&firmware_vm) && firmware_vm.control.failed && !firmware_vm.control.paused);
        assert(phase == machine_faulted && quiesces == 1 && final_frames == 1);
        assert(!machine_flushes && !backing_flushes && firmware_vm.control.stop_hash == 0);
        return;
    }
    start_and_stop();
    assert(final_frames == 1);
    fail_start = !strcmp(name, "start-failed");
    fail_round = !strcmp(name, "round-failed");
    fail_display = !strcmp(name, "graphics-failed");
    if (fail_start || fail_round || fail_display) {
        assert(fmg_start(&firmware_vm) && firmware_vm.control.failed && firmware_vm.control.paused);
        assert(resume_logs == 0 && rounds == (fail_start ? 1u : 2u));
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
        assert(!firmware_vm.control.paused && phase == machine_running);
        if (stop_mid) {
            assert(!fmg_stop(&firmware_vm) && quiesces == 2 && phase == machine_quiesced);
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
