#include "../../hvpp/vm/entry_adapters.h"
#include "../core/firmware_interrupts.h"
#include "../core/firmware_vcpu.h"
#include "../../hvpp/vm/vcpu/lapic_transfer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define FW_CPU_COUNT 2
static struct {
 struct firmware_interrupt_runtime interrupts;
 struct firmware_vcpu_execution bsp;
 struct { struct firmware_vcpu_execution execution; } aps[1];
} firmware_vm;
static struct guest_apic *firmware_lapic(unsigned id) {
    return id ? &firmware_vm.aps[id-1].execution.lapic : &firmware_vm.bsp.lapic;
}
static bool win_irq_active(void) { return true; }
static void win_pmu_interrupt(struct lvn_context *native, struct guest_apic *apic) {
    (void)native; (void)apic;
}
static bool linux_lapic_poll(unsigned id, uint64_t *now) {
    (void)id; *now = 0; return true;
}
static unsigned calls, current_id;
static bool fail_write;
static uint64_t expected;
static bool pic_write(void *context, uint32_t field, uint64_t value) {
    (void)context;
    assert(field == 0x4016 && value == expected);
    struct guest_apic *apic = firmware_lapic(current_id);
    if (value == UINT32_C(0x80000202)) assert(apic->nmi_pending);
    else {
        assert(apic->irq.irr[2] & (1u << 16));
        assert(!(apic->irq.isr[2] & (1u << 16)));
    }
    calls++;
    return !fail_write;
}
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window){
 *want_window=false;
 if(!win_irq_active()||id>=FW_CPU_COUNT)return 0;
 const struct syle_l2_event_ops ops={win_pmu_interrupt,linux_lapic_poll};
 return syle_l2_interrupt(firmware_lapic(id),id?&firmware_vm.aps[id-1].execution.native:&firmware_vm.bsp.native,
                          id,&ops,pin,block,rflags,entry_event,halted,want_window);
}
static bool nested_win_l2_stage(unsigned id,uint64_t event){
 return syle_l2_stage(firmware_lapic(id),&firmware_vm.interrupts,id,event,pic_write);
}

int main(void) {
    for (unsigned id = 0; id < 2; id++)
    for (unsigned nmi = 0; nmi < 2; nmi++)
    for (unsigned fail = 0; fail < 2; fail++) {
        current_id = id; calls = 0; fail_write = fail;
        firmware_vm.interrupts.staged = firmware_vm.interrupts.accepted = 0;
        struct guest_apic *apic = firmware_lapic(id);
        guest_apic_init(apic, 0); apic->irq.svr = 0x1ff;
        assert(guest_apic_enqueue(apic, 0x50, true));
        apic->nmi_pending = nmi;
        struct guest_apic before = *apic;
        uint64_t event = 0; bool halted = false, window = false;
        assert(nested_win_l2_interrupt(id, 0, 0, 0x202, &event, &halted, &window) == 1);
        assert(!memcmp(apic, &before, sizeof before) && !calls);
        expected = nmi ? UINT32_C(0x80000202) : UINT32_C(0x80000050);
        assert(event == expected);
        assert(nested_win_l2_stage(id, event) == !fail);
        assert(calls == 1);
        if (fail) assert(!memcmp(apic, &before, sizeof before));
        else if (nmi) {
            assert(!apic->nmi_pending);
            assert(apic->irq.irr[2] & (1u << 16));
        } else {
            assert(!(apic->irq.irr[2] & (1u << 16)));
            assert(apic->irq.isr[2] & (1u << 16));
            assert(apic->tmr[2] & (1u << 16));
        }
        assert(firmware_vm.interrupts.staged == (!id && !nmi && !fail));
    }
    struct guest_apic *apic = firmware_lapic(0);
    guest_apic_init(apic, 0); apic->irq.svr = 0x1ff;
    assert(guest_apic_enqueue(apic, 0x50, false));
    struct guest_apic before = *apic;
    uint64_t event = 0; bool halted = false, window = false;
    assert(nested_win_l2_interrupt(0, 1, 0, 0x202, &event, &halted, &window) == 0);
    assert(!event && !memcmp(apic, &before, sizeof before));
    assert(nested_win_l2_interrupt(0, 0, 1, 0x202, &event, &halted, &window) == 0);
    assert(window && !event && !memcmp(apic, &before, sizeof before));
    calls = 0;
    assert(!nested_lapic_transfer(apic, UINT64_C(0x180000050), 0, pic_write));
    assert(!calls && !memcmp(apic, &before, sizeof before));
    puts("nested LAPIC: selection retention, failed write, IRQ/NMI transfer and gates PASS");
}
