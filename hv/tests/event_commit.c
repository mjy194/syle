#include "../../hvpp/vm/vcpu/guest_apic.h"
#include "../../hvpp/vm/vcpu/events.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct fixture {
    struct vcpu_event_commit commit;
    struct guest_apic apic;
    unsigned calls, irq_vector;
    bool fail, recurse, drop_busy;
};
static bool clear(void *context, uint32_t field, uint64_t value) {
    struct fixture *f = context;
    assert(field == 0x4016 && value == 0);
    f->calls++;
    /* The live pending state must survive until the hardware clear succeeds. */
    uint8_t vector;
    assert(guest_apic_select(&f->apic, &vector) && vector == f->irq_vector);
    if (f->recurse)
        assert(!vcpu_event_commit(&f->commit, &f->apic, 0x50, true, 52, 0, f, clear));
    if (f->drop_busy) f->commit.busy = false;
    return !f->fail;
}
static bool stage_nmi(void *context, uint32_t field, uint64_t value) {
    struct fixture *f = context;
    assert(field == 0x4016 && value == UINT32_C(0x80000202));
    assert(f->apic.nmi_pending && !f->commit.vector);
    f->calls++;
    if (f->recurse)
        assert(!vcpu_event_stage_nmi(&f->commit, &f->apic, f, stage_nmi));
    if (f->drop_busy) f->commit.busy = false;
    return !f->fail;
}
static bool stage_irq(void *context, uint32_t field, uint64_t value) {
    struct fixture *f = context;
    assert(field == 0x4016 && value == (UINT32_C(0x80000000) | f->irq_vector));
    assert(!f->commit.vector);
    f->calls++;
    if (f->recurse)
        assert(!vcpu_event_stage_irq(&f->commit, &f->apic, 0x50, f, stage_irq));
    if (f->drop_busy) f->commit.busy = false;
    return !f->fail;
}
static void init(struct fixture *f) {
    *f = (struct fixture){0};
    f->irq_vector = 0x50;
    guest_apic_init(&f->apic, 0);
    f->apic.irq.svr = 0x1ff;
    assert(guest_apic_enqueue(&f->apic, 0x50, true));
}
int main(void) {
    struct fixture f;
    for (unsigned test = 0; test < 8; test++) {
        init(&f);
        assert(vcpu_event_stage_irq(&f.commit, &f.apic, 0x50, &f, stage_irq));
        bool safe = true;
        uint64_t reason = 52, vectoring = 0;
        unsigned vector = 0x50;
        switch (test) {
        case 0: safe = false; break;
        case 1: reason |= UINT64_C(1) << 31; break;
        case 2: vectoring = UINT64_C(1) << 31; break;
        case 3: vector = 0x150; break;
        case 4: vector = 0x51; break;
        case 5: f.fail = true; break;
        case 6: f.recurse = true; break;
        case 7: vectoring = UINT64_C(1) << 32; break;
        }
        struct guest_apic before = f.apic;
        assert(!vcpu_event_commit(&f.commit, &f.apic, vector, safe, reason, vectoring, &f, clear));
        assert(!memcmp(&f.apic, &before, sizeof before));
        assert(f.commit.failed && !f.commit.busy);
        assert(f.calls == 1u + (test == 5 || test == 6));
        assert(f.commit.vector == 0x50);
        unsigned calls = f.calls;
        assert(!vcpu_event_commit(&f.commit, &f.apic, 0x50, true, 52, 0, &f, clear));
        assert(f.calls == calls);
    }
    init(&f);
    assert(vcpu_event_stage_irq(&f.commit, &f.apic, 0x50, &f, stage_irq));
    assert(vcpu_event_commit(&f.commit, &f.apic, 0x50, true, 52, 0, &f, clear));
    assert(f.calls == 2 && !f.commit.failed && !f.commit.busy && !f.commit.vector);
    assert(!(f.apic.irq.irr[2] & (1u << 16)));
    assert(f.apic.irq.isr[2] & (1u << 16));
    assert(f.apic.tmr[2] & (1u << 16));
    assert(!(f.apic.pending_level[2] & (1u << 16)));
    /* A fixed IPI can use a vector below the device IRQ range. */
    for (unsigned vector = 0x10; vector < 0x20; ++vector) {
        init(&f);
        f.apic.irq.irr[2] = 0;
        f.apic.pending_level[2] = 0;
        f.irq_vector = vector;
        const uint32_t bit = UINT32_C(1) << vector;
        assert(!guest_apic_enqueue(&f.apic, vector, false));
        assert(lapic_enqueue_fixed(&f.apic.irq, vector));
        assert(vcpu_event_stage_irq(&f.commit, &f.apic, vector, &f, stage_irq));
        assert(f.commit.vector == vector && f.apic.irq.irr[0] == bit);
        assert(vcpu_event_commit(&f.commit, &f.apic, vector, true, 52, 0, &f, clear));
        assert(f.calls == 2 && !f.commit.vector && !f.apic.irq.irr[0]);
        assert(f.apic.irq.isr[0] == bit && !f.apic.tmr[0]);
    }
    /* An unsolicited receipt cannot consume pending state. */
    init(&f);
    assert(!vcpu_event_commit(&f.commit, &f.apic, 0x50, true, 52, 0, &f, clear));
    assert(f.commit.failed && !f.calls);
    for (unsigned failure = 0; failure < 6; failure++) {
        init(&f);
        struct guest_apic before = f.apic;
        unsigned vector = 0x50;
        switch (failure) {
        case 0: f.fail = true; break;
        case 1: f.recurse = true; break;
        case 2: vector = 0x150; break;
        case 3: vector = 0x51; break;
        case 4: f.apic.irq.tpr = 0x80; before = f.apic; break;
        case 5:
            f.apic.nmi_pending = true; before = f.apic;
            assert(vcpu_event_stage_irq(&f.commit, &f.apic, 0x50, &f, stage_irq));
            assert(!vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
            assert(f.commit.failed && f.commit.vector == 0x50 && f.calls == 1);
            assert(!memcmp(&f.apic, &before, sizeof before));
            continue;
        }
        assert(!vcpu_event_stage_irq(&f.commit, &f.apic, vector, &f, stage_irq));
        assert(f.commit.failed && !f.commit.vector && !f.commit.busy);
        assert(!memcmp(&f.apic, &before, sizeof before));
        assert(f.calls == (failure < 2));
    }
    /* Only a staged NMI can be acknowledged. */
    init(&f);
    assert(!vcpu_event_commit(&f.commit, &f.apic, 2, true, 52, 0, &f, clear));
    assert(f.commit.failed && !f.calls);
    for (unsigned failure = 0; failure < 2; failure++) {
        init(&f);
        f.apic.nmi_pending = true;
        f.fail = !failure; f.recurse = failure;
        assert(!vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
        assert(f.commit.failed && !f.commit.busy && !f.commit.vector);
        assert(f.apic.nmi_pending && f.calls == 1);
    }
    init(&f);
    f.apic.nmi_pending = true;
    assert(vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
    assert(f.commit.vector && !f.apic.nmi_pending);
    /* A second arrival remains pending when the first reservation completes. */
    f.apic.nmi_pending = true;
    struct guest_apic before = f.apic;
    assert(vcpu_event_commit(&f.commit, &f.apic, 2, true, 52, 0, &f, clear));
    assert(!memcmp(&f.apic, &before, sizeof before));
    assert(!f.commit.vector && f.apic.nmi_pending);
    assert(vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
    f.fail = true;
    assert(!vcpu_event_commit(&f.commit, &f.apic, 2, true, 52, 0, &f, clear));
    assert(f.commit.failed && f.commit.vector);
    unsigned calls = f.calls;
    assert(!vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
    assert(f.calls == calls);
    /* Failed entry retains the reservation; another event cannot consume it. */
    for (unsigned wrong_event = 0; wrong_event < 2; wrong_event++) {
        init(&f); f.apic.nmi_pending = true;
        assert(vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi));
        assert(!vcpu_event_commit(&f.commit, &f.apic, wrong_event ? 0x50 : 2,
            wrong_event, 52, 0, &f, clear));
        assert(f.commit.failed && f.commit.vector && f.calls == 1);
    }
    /* Losing transaction ownership during a callback must not publish state. */
    for (unsigned operation = 0; operation < 3; operation++) {
        init(&f);
        if (operation == 1) f.apic.nmi_pending = true;
        if (operation == 2) assert(vcpu_event_stage_irq(&f.commit, &f.apic, 0x50, &f, stage_irq));
        struct guest_apic saved = f.apic;
        f.drop_busy = true;
        bool ok = operation == 0 ? vcpu_event_stage_irq(&f.commit, &f.apic, 0x50, &f, stage_irq) :
                  operation == 1 ? vcpu_event_stage_nmi(&f.commit, &f.apic, &f, stage_nmi) :
                  vcpu_event_commit(&f.commit, &f.apic, 0x50, true, 52, 0, &f, clear);
        assert(!ok && f.commit.failed && !f.commit.busy);
        assert(f.commit.vector == (operation == 2 ? 0x50u : 0));
        assert(!memcmp(&saved, &f.apic, sizeof saved));
    }
    puts("event commit: IRQ publish, NMI reservation/arrival, failures and reentry PASS");
}
