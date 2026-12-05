#include "../core/firmware_control.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct firmware_vm { struct firmware_control control; };

int main(void) {
    struct firmware_vm a = {0}, b = {0};
    assert(firmware_control_send(&a.control, 1) == -SYLE_GUEST_EBACKEND);
    assert(firmware_control_recv(&a.control) == -SYLE_GUEST_EBACKEND);
    a.control.prepared = b.control.prepared = true;
    a.control.owned = true; a.control.generation = 41;
    assert(firmware_control_send(&b.control, 0xaa) == 0);
    for (unsigned round = 0; round < 40; round++) {
        for (unsigned i = 0; i < 16; i++) assert(firmware_control_send(&a.control, (uint8_t)(round + i)) == 0);
        assert(firmware_control_space(&a.control) == 0 && firmware_control_space(&b.control) == 15);
        struct firmware_control before = a.control;
        assert(firmware_control_send(&a.control, 0xff) == -SYLE_GUEST_EBUSY);
        assert(!memcmp(&before, &a.control, sizeof before));
        for (unsigned i = 0; i < 16; i++) {
            uint8_t value = 0;
            assert(firmware_control_peek(&a.control, &value) && value == (uint8_t)(round+i));
            assert(a.control.rx_delivered == round * 16 + i);
            /* A stalled virtual device must leave the head available. */
            assert(firmware_control_peek(&a.control, &value) && value == (uint8_t)(round+i));
            firmware_control_consume(&a.control);
        }
        uint8_t value;
        assert(!firmware_control_peek(&a.control, &value));
    }
    uint8_t value;
    assert(firmware_control_peek(&b.control, &value) && value == 0xaa);
    for (unsigned round = 0; round < 3; round++) {
        for (unsigned i = 0; i < 4096; i++) assert(firmware_control_emit(&a.control, (uint8_t)i));
        struct firmware_control before = a.control;
        assert(!firmware_control_emit(&a.control, 0xff));
        assert(!memcmp(&before, &a.control, sizeof before));
        assert(firmware_control_recv(&b.control) == -SYLE_GUEST_EBUSY);
        a.control.failed = true;
        assert(firmware_control_send(&a.control, 1) == -SYLE_GUEST_EBACKEND);
        assert(firmware_control_space(&a.control) == -SYLE_GUEST_EBACKEND);
        for (unsigned i = 0; i < 4096; i++) assert(firmware_control_recv(&a.control) == (uint8_t)i);
        assert(firmware_control_recv(&a.control) == -SYLE_GUEST_EBUSY);
        a.control.failed = false;
    }
    assert(a.control.rx_sent == 640 && a.control.rx_delivered == 640);
    assert(a.control.tx_produced == 12288 && a.control.tx_received == 12288);
    firmware_control_reset_io(&a.control);
    assert(!a.control.rx_count && !a.control.tx_count && !a.control.rx_sent && !a.control.tx_received);
    assert(a.control.owned && a.control.prepared && a.control.generation == 41);
    assert(b.control.rx_count == 1 && b.control.rx_sent == 1);
    puts("firmware control: per-VM queues, queue wrap, rejection retention and failed-backend drain PASS");
}
