#include "../../hvpp/boot/uefi_machine_control.h"
#include "../core/firmware_vm.h"
#include "../core/firmware_host_pool.h"
#include "../../hvpp/boot/firmware_memory_api.h"
#include "../../hvpp/boot/uefi_machine.h"
#include "../../hvpp/vm/runtime_abi.h"
#include "../linux_host_clock_runtime.h"
#include "../../hvpp/boot/managed_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Compile the real managed prepare/release functions against boundary mocks.
 * The separate memory_lifecycle test exercises the real C++/page allocator. */
static struct firmware_vm firmware_vm;
static struct firmware_host_pool host_pool;
static bool fmg_bind_dispatch(struct firmware_vm *vm) { return vm == &firmware_vm; }
static bool fmg_uefi_release_all(void *ctx);
static struct lhcr_source clock_source;
bool syle_vm_bind_clock(void *ctx, bool (*sample)(void *, uint64_t *)) {
    assert(ctx == &clock_source && sample); return true;
}
static struct vm_device_state owned_devices;
struct vm_device_state *syle_vm_create_devices(void) { owned_devices=(struct vm_device_state){0};return &owned_devices; }
struct syle_vm_handle syle_vm_active_handle(void) { return (struct syle_vm_handle){0}; }
static bool fail_device_unbind;
static unsigned device_unbinds, machine_configs;
bool syle_vm_unbind_devices(void) {
    assert(!owned_devices.disk_attached && !owned_devices.block_work.active);
    ++device_unbinds;
    return !fail_device_unbind;
}
static struct fwm_cpp_info memory_info;
static bool memory_bound, win_warm_restart, dma_active, fail_dma, fail_memory, fail_machine_reap;
static bool observation_deferred, observation_finished, console_sample_quiet;
static struct { bool failed; unsigned dropped_bytes, encoded_bytes; } observation_trace;
static unsigned depth, dma_closes, store_closes, memory_closes, memory_retains;
static unsigned fresh_domains, runtime_prepares, machine_reaps;
static uint64_t allocated_pages;
struct host_context { unsigned token; };
struct page_stats { uint64_t allocated_pages; };

static struct host_context fmg_enter(void) {
    assert(!depth); depth = 1; return (struct host_context){7};
}
static void fmg_leave(struct host_context *context) {
    assert(depth == 1 && context->token == 7); depth = 0;
}
static struct page_stats pmm_get_stats(void) { return (struct page_stats){allocated_pages}; }
static bool syle_vm_close_cpu(unsigned id,struct lvs_state *state) { (void)id; return !state->host_dirty && !state->execution; }
static bool safe(void) { return true; }
static void fatal(void) { assert(!"unexpected fatal path"); }
static void log_text(const char *text) { (void)text; }
static void log_hex(uint64_t value) { (void)value; }
static void host_log_checkpoint(void) {}
static void fmg_dump_failure_log(void) {}
static void fmp_report(void) {}
static int pmm_free_page(uint64_t page) { (void)page; assert(!"unexpected TPR page"); return 0; }
static bool fmg_memory_can_release(void *context, const struct firmware_memory *memory) {
    return context == &firmware_vm && memory == &firmware_vm.memory;
}
static bool fmg_memory_can_retain(void *context, const struct firmware_memory *memory) {
    return fmg_memory_can_release(context, memory);
}
static bool fmg_memory_quiescent(void *context,const struct firmware_memory *memory) {
    return context==&firmware_vm&&memory==&firmware_vm.memory;
}
static bool fmg_memory_invalidate(void *context,const struct firmware_memory *memory,uint64_t root) {
    return fmg_memory_quiescent(context,memory)&&root==memory->eptp;
}
static void fmg_fresh_domain(struct firmware_vm *vm) {
    assert(vm == &firmware_vm); ++fresh_domains;
}
bool syle_uefi_machine_configure(const struct syle_uefi_machine_config *cfg, void *ctx,
                                 bool (*q)(void *), bool (*f)(void *), bool (*r)(void *)) {
    (void)cfg; (void)q; (void)f; (void)r;
    struct firmware_vm *vm = ctx;
    assert(vm == &firmware_vm && vm->control.owned && vm->devices.state == &owned_devices);
    assert(vm->control.generation && !vm->control.prepared);
    ++machine_configs;
    return true;
}
static bool fmg_prepare_runtime(struct firmware_vm *vm) {
    assert(vm == &firmware_vm && machine_configs == runtime_prepares + 1);
    ++runtime_prepares;
    return true;
}
static bool pci_pt_active(void) { return false; }
static bool host_dma_active(void) { return dma_active; }
static bool pci_pt_shutdown(void) {
    assert(firmware_vm.control.owned && !win_warm_restart);
    ++dma_closes;
    if (fail_dma) return false;
    dma_active = false;
    return true;
}
static bool persistent_store_close(struct firmware_vm *vm) {
    assert(vm == &firmware_vm && vm->control.owned && !dma_active && !win_warm_restart);
    ++store_closes;
    vm->devices.backing.store.sectors = 0;
    return true;
}
bool lvh_release_vmcs(struct lvh_context *host) {
    assert(host == &host_pool.bsp.host);
    host->vmcs.page = 0;
    host->vmcs.detached = true;
    return true;
}
void vfr_abort(struct vfr *adapter) { adapter->active = false; }

bool fwm_cpp_bind(struct firmware_memory *memory, const struct fwm_cpp_lifecycle_ops *ops) {
    assert(memory == &firmware_vm.memory && ops->context == &firmware_vm);
    memory_bound = true;
    return true;
}
bool fwm_cpp_query(const struct firmware_memory *memory, struct fwm_cpp_info *out) {
    assert(memory == &firmware_vm.memory);
    if (!memory_bound) return false;
    *out = memory_info;
    return true;
}
bool fwm_cpp_can_reset(const struct firmware_memory *memory, bool retained) {
    assert(memory == &firmware_vm.memory);
    if (!memory_bound) return false;
    return retained ? memory_info.phase == fwm_cpp_retained :
        memory_info.phase == fwm_cpp_empty || memory_info.phase == fwm_cpp_closed;
}
bool fwm_cpp_retain(struct firmware_memory *memory) {
    assert(memory == &firmware_vm.memory && firmware_vm.control.owned);
    ++memory_retains;
    if (memory_info.phase != fwm_cpp_published && memory_info.phase != fwm_cpp_retained) return false;
    memory_info.phase = fwm_cpp_retained;
    return true;
}
bool fwm_cpp_release(struct firmware_memory *memory) {
    assert(memory == &firmware_vm.memory && firmware_vm.control.owned);
    assert(!dma_active && !firmware_vm.devices.backing.store.sectors && !firmware_vm.devices.disk_ram.active);
    ++memory_closes;
    /* fwm_release revokes admission before returning individual pages. */
    memory->prepared = false;
    if (fail_memory) {
        memory_info.phase = fwm_cpp_failed;
        return false;
    }
    memory_info.phase = fwm_cpp_closed;
    allocated_pages = firmware_vm.control.baseline_pages;
    return true;
}

bool syle_uefi_machine_reap(void) {
    assert(depth == 1 && firmware_vm.control.owned);
    assert(memory_info.phase == (win_warm_restart ? fwm_cpp_retained : fwm_cpp_closed));
    ++machine_reaps;
    // Configured path runs the real callback, idle path leaves cleanup to RELEASE.
    return !fail_machine_reap && (!machine_configs || fmg_uefi_release_all(&firmware_vm));
}

#include "managed_memory.inc"

static void control_profile(void *ctx, struct syle_uefi_control_profile *profile) {
    assert(ctx == &firmware_vm);
    profile->machine.vcpu_count = 1;
}
struct syle_uefi_control_io *syle_uefi_control_provider(void) {
    static struct syle_uefi_control_io io = {
        .ctx = &firmware_vm, .state = &firmware_vm.control, .release_devices = fmg_uefi_release_all,
        .profile = control_profile, .reserve = fmg_reserve, .prepare_started = fmg_prepare_started, .activate = fmg_activate,
        .prepare_failed = fmg_prepare_failed, .prepare_complete = fmg_prepare_complete,
    };
    return &io;
}

static void setup(void) {
    assert(!depth);
    memset(&firmware_vm, 0, sizeof firmware_vm);
    memset(&host_pool, 0, sizeof host_pool);
    memory_info = (struct fwm_cpp_info){0};
    memory_bound = win_warm_restart = dma_active = fail_dma = fail_memory = fail_machine_reap = false;
    observation_deferred = observation_finished = console_sample_quiet = false;
    dma_closes = store_closes = memory_closes = memory_retains = 0;
    fresh_domains = runtime_prepares = machine_reaps = 0;
    machine_configs = device_unbinds = 0;
    fail_device_unbind = false;
    host_pool.resources.resources_ready = true;
    host_pool.bsp.host.cpu.active = true;
    host_pool.bsp.host.vmcs.detached = true;
    host_pool.count = 1;
    allocated_pages = firmware_vm.control.baseline_pages = 100;
}
static void retained_bank(void) {
    memory_bound = true;
    memory_info.phase = fwm_cpp_retained;
    memory_info.published = true;
    firmware_vm.memory.prepared = true;
    firmware_vm.devices.backing.store.sectors = 1;
    firmware_vm.devices.disk_ram.active = true;
    dma_active = true;
    allocated_pages = 101;
}
static bool clock_sample(void *ctx, struct lhc_sample *out) {
    *out = *(struct lhc_sample *)ctx; return true;
}
static void clock_units(void) {
    struct lhc_sample sample = {15000001, 7, 2};
    struct lhcr_source source = {.properties = {10000000, 7, 2, true, true},
                                 .ctx = &sample, .sample = clock_sample};
    uint64_t ns = 42;
    assert(fmg_clock_sample_ns(&source, &ns) && ns == 1500000100);
    sample.epoch = 8;
    assert(!fmg_clock_sample_ns(&source, &ns) && ns == 1500000100);
    sample.epoch = 7; sample.cpu = 3;
    assert(!fmg_clock_sample_ns(&source, &ns));
    sample.cpu = 2; sample.tsc = UINT64_MAX;
    assert(!fmg_clock_sample_ns(&source, &ns));
}

int main(void) {
    clock_units();
    setup();
    assert(!fmg_release(&firmware_vm) && !dma_closes && !memory_closes);
    firmware_vm.control.generation = UINT64_MAX;
    assert(fmg_prepare(&firmware_vm, SYLE_GUEST_BOOT_PROFILE));
    assert(!memory_bound && !fresh_domains && !runtime_prepares);
    assert(!fmg_release(&firmware_vm));

    // Warm release has dropped control.owned but still owns RAM, store and DMA.
    // The actual prepare rejects the exhausted generation before reacquiring it.
    setup(); retained_bank();
    firmware_vm.control.generation = UINT64_MAX;
    win_warm_restart = true;
    assert(fmg_prepare(&firmware_vm, SYLE_GUEST_BOOT_PROFILE));
    assert(!firmware_vm.control.owned && !fresh_domains && !runtime_prepares);
    assert(memory_info.phase == fwm_cpp_retained && allocated_pages == 101);
    win_warm_restart = false; // fmg_start clears it after the failed prepare.
    fail_dma = true;
    assert(fmg_release(&firmware_vm));
    assert(firmware_vm.control.owned && firmware_vm.control.failed && dma_active);
    assert(dma_closes == 1 && !store_closes && !memory_closes && !machine_reaps);
    assert(firmware_vm.control.baseline_pages == 100 && memory_info.phase == fwm_cpp_retained);
    fail_dma = false;
    assert(!fmg_release(&firmware_vm));
    assert(!firmware_vm.control.owned && memory_info.phase == fwm_cpp_closed && allocated_pages == 100);
    assert(dma_closes == 2 && store_closes == 1 && memory_closes == 1 && machine_reaps == 1);
    assert(!fmg_release(&firmware_vm) && memory_closes == 1);

    // Recovery also forces cold cleanup if the caller has not cleared its warm
    // request. A failed backing release keeps ownership for the next attempt.
    setup(); retained_bank(); win_warm_restart = true; fail_memory = true;
    assert(fmg_release(&firmware_vm));
    assert(!win_warm_restart && firmware_vm.control.owned && !memory_retains);
    assert(memory_info.phase == fwm_cpp_failed && !firmware_vm.memory.prepared && allocated_pages == 101);
    fail_memory = false;
    assert(!fmg_release(&firmware_vm) && memory_closes == 2 && allocated_pages == 100);

    // A partially applied warm reset already has owned=true and failed memory.
    // It must close the retained device dependencies, never call retain again.
    setup(); retained_bank(); firmware_vm.control.owned = true;
    memory_info.phase = fwm_cpp_failed; win_warm_restart = true;
    assert(!fmg_release(&firmware_vm));
    assert(!win_warm_restart && !memory_retains && memory_closes == 1 && store_closes == 1 && dma_closes == 1);

    // An outstanding job retains the device bank and prevents any hardware close.
    setup(); retained_bank(); firmware_vm.control.owned = true;
    firmware_vm_bind_devices(&firmware_vm,&owned_devices);
    owned_devices.disk_attached = owned_devices.block_work.active = true;
    assert(fmg_release(&firmware_vm) && !dma_closes && !store_closes && !memory_closes);
    assert(firmware_vm.devices.state == &owned_devices && owned_devices.disk_attached);
    owned_devices.block_work.active = false; firmware_vm.devices.backing.pending = true;
    assert(fmg_release(&firmware_vm) && !dma_closes);
    firmware_vm.devices.backing.pending = false; fail_dma = true;
    assert(fmg_release(&firmware_vm) && owned_devices.disk_attached);
    fail_dma = false;
    assert(!fmg_release(&firmware_vm) && !owned_devices.disk_attached && !firmware_vm.devices.disk);

    setup(); memory_bound = true;
    assert(!fmg_release(&firmware_vm) && !memory_closes);
    memory_info.phase = fwm_cpp_closed;
    assert(!fmg_release(&firmware_vm) && !memory_closes);
    // A failed reap must not redo the already-completed memory operation.
    setup();
    retained_bank();
    firmware_vm.control.owned = true;
    fail_machine_reap = true;
    assert(fmg_release(&firmware_vm));
    assert(firmware_vm.control.owned && !firmware_vm.memory.prepared && memory_info.phase == fwm_cpp_closed);
    assert(machine_reaps == 1 && memory_closes == 1 && allocated_pages == 100);
    fail_machine_reap = false;
    assert(!fmg_release(&firmware_vm));
    assert(!firmware_vm.control.owned && machine_reaps == 2 && memory_closes == 1);

    setup();
    retained_bank();
    memory_info.phase = fwm_cpp_published;
    firmware_vm.control.owned = true;
    win_warm_restart = fail_machine_reap = true;
    assert(fmg_release(&firmware_vm));
    assert(firmware_vm.control.owned && firmware_vm.memory.prepared && memory_info.phase == fwm_cpp_retained);
    assert(machine_reaps == 1 && memory_retains == 1 && !memory_closes && allocated_pages == 101);
    fail_machine_reap = false;
    assert(!fmg_release(&firmware_vm));
    assert(!firmware_vm.control.owned && machine_reaps == 2 && memory_retains == 1 && !memory_closes);
    assert(dma_active && firmware_vm.devices.backing.store.sectors == 1 && allocated_pages == 101);

    // A configured machine retains the device binding when its reap callback fails.
    setup();
    memory_bound = true;
    memory_info.phase = fwm_cpp_closed;
    assert(!fmg_prepare(&firmware_vm, SYLE_GUEST_BOOT_PROFILE));
    assert(machine_configs == 1 && runtime_prepares == 1);
    fail_device_unbind = true;
    assert(fmg_release(&firmware_vm));
    assert(firmware_vm.control.owned && firmware_vm.devices.state == &owned_devices);
    assert(machine_reaps == 1 && device_unbinds == 1 && !memory_closes);
    fail_device_unbind = false;
    assert(!fmg_release(&firmware_vm));
    assert(!firmware_vm.control.owned && !firmware_vm.devices.state);
    assert(machine_reaps == 2 && device_unbinds == 2 && !memory_closes);

    puts("firmware memory owner: actual prepare/release, retained handoff, cold fallback and failed close retry PASS");
}
