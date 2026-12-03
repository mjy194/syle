#include "../core/firmware_interrupts.h"
#include "../core/firmware_vcpu.h"
#include <assert.h>
#include <stdio.h>

static struct test_device_state {
 struct {struct {int uart;} uart;} legacy;
 struct {struct {bool sci_enabled,timer_irq_enabled,timer_status;} pm;} pci;
} device_state;
static struct {struct firmware_interrupt_runtime interrupts;struct firmware_vcpu_execution bsp;
 struct {struct test_device_state *state;} devices;} firmware_vm={.devices={.state=&device_state}};
static uint64_t event;
static uint64_t blocking;
static bool write_ok = true;
#define perf_priority(...) ((void)0)
#define perf_irq_event(...) ((void)0)
static void win_pmu_interrupt(void *cpu, struct guest_apic *apic) {
    (void)cpu; (void)apic;
}
static bool win_ps2_poll(void) { return true; }
static bool linux_uart_irq_level(void *uart) { (void)uart; return false; }
static bool firmware_irq_line(void *vm,unsigned pin, bool level) {
    assert(vm==&firmware_vm);
    (void)pin; (void)level; return true;
}
static bool win_lapic_time(uint64_t *now) { *now = 0; return true; }
static bool win_bsp_timer_poll(uint64_t now) { (void)now; return true; }
static bool win_tpr_threshold(void) { return true; }
static bool rd(uint32_t field, uint64_t *value) {
    switch (field) {
    case 0x6820: *value = 0x202; return true;
    case 0x4824: *value = blocking; return true;
    case 0x4000: *value = 1u << 5; return true;
    case 0x4016: *value = event; return true;
    default: assert(false); return false;
    }
}
static bool wr(uint32_t field, uint64_t value) {
    assert(field == 0x4016);
    if (!write_ok) return false;
    event = value; return true;
}
static bool pic_write(void *context, uint32_t field, uint64_t value) {
    (void)context; return wr(field, value);
}
/* Extracted production functions, not copies maintained by this fixture. */
#include "runtime_priority.inc"

int main(void) {
    guest_apic_init_mode(&firmware_vm.bsp.lapic, 0, false);
    firmware_vm.bsp.lapic.irq.svr = 0x1ff;
    assert(guest_apic_enqueue(&firmware_vm.bsp.lapic, 0x50, false));
    unsigned injected = 0;
    firmware_vm.bsp.lapic.irq.tpr = 0x80;
    firmware_vm.bsp.firmware_apic.device.apic.irq.tpr = 0;
    assert(win_irq_before(&injected));
    assert(!injected && !event && !firmware_vm.interrupts.staged);
    assert(firmware_vm.bsp.lapic.irq.tpr == 0x80);

    /* Hardware readback updates only the active vCPU bank. */
    uint8_t shadow = 0;
    firmware_vm.bsp.tpr.value = &shadow;
    firmware_vm.bsp.firmware_apic.device.apic.irq.tpr = 0xf0;
    win_tpr_readback("test");
    assert(!firmware_vm.bsp.lapic.irq.tpr);
    assert(firmware_vm.bsp.firmware_apic.device.apic.irq.tpr == 0xf0);
    write_ok = false;
    assert(!win_irq_before(&injected));
    assert(!injected && !event && !firmware_vm.interrupts.staged);
    assert(firmware_vm.bsp.event_commit.failed && !firmware_vm.bsp.event_commit.vector);
    uint8_t vector;
    assert(guest_apic_select(&firmware_vm.bsp.lapic, &vector) && vector == 0x50);
    /* A poisoned domain cannot retry, even if the hardware writer recovers. */
    write_ok = true;
    assert(!win_irq_before(&injected));
    assert(!injected && !event && !firmware_vm.interrupts.staged);
    /* New isolated test domain for the successful entry case. */
    firmware_vm.bsp = (struct firmware_vcpu_execution){0};
    firmware_vm.bsp.firmware_apic.device.apic.irq.tpr = 0xf0;
    guest_apic_init_mode(&firmware_vm.bsp.lapic, 0, false);
    firmware_vm.bsp.lapic.irq.svr = 0x1ff;
    assert(guest_apic_enqueue(&firmware_vm.bsp.lapic, 0x50, false));
    assert(win_irq_before(&injected));
    assert(injected == 0x50 && event == 0x80000050 && firmware_vm.interrupts.staged == 1);
    assert(firmware_vm.bsp.event_commit.vector == 0x50);
    /* Staging does not consume IRR; acceptance belongs to entry completion. */
    assert(guest_apic_select(&firmware_vm.bsp.lapic, &vector) && vector == 0x50);
    assert(firmware_vm.bsp.firmware_apic.device.apic.irq.tpr == 0xf0);
    /* Exercise the actual native NMI gate, including architectural blocking. */
    firmware_vm.bsp = (struct firmware_vcpu_execution){0};
    firmware_vm.bsp.firmware_apic.device.apic.irq.tpr = 0xf0;
    guest_apic_init_mode(&firmware_vm.bsp.lapic, 0, false);
    firmware_vm.bsp.lapic.nmi_pending = true;
    injected = 0; event = 0; blocking = 8;
    assert(win_irq_before(&injected));
    assert(!injected && !event && firmware_vm.bsp.lapic.nmi_pending);
    assert(!firmware_vm.bsp.event_commit.vector);
    blocking = 0;
    assert(win_irq_before(&injected));
    assert(injected == 2 && event == UINT32_C(0x80000202));
    assert(!firmware_vm.bsp.lapic.nmi_pending && firmware_vm.bsp.event_commit.vector);
    assert(vcpu_event_commit(&firmware_vm.bsp.event_commit, &firmware_vm.bsp.lapic,
        2, true, 52, 0, 0, pic_write));
    assert(!event && !firmware_vm.bsp.event_commit.vector);
    puts("runtime priority: active TPR, failed staging and native NMI gate PASS");
}
