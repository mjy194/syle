#include <assert.h>
#include "../devices/virtio_blk/xhci_bot.c"

int main(void) {
    uint32_t caps[12] = {0};
    caps[1]=2u | (4u<<8) | (2u<<24);
    caps[2]=0x20425355; caps[3]=1u | (12u<<8);
    caps[5]=2u | (3u<<24);
    caps[6]=0x20425355; caps[7]=13u | (2u<<8); caps[8]=3;
    read_port_protocols((volatile uint8_t *)caps,4,sizeof caps,14);
    assert(!port_protocol[12].superspeed && port_protocol[13].superspeed);
    assert(port_protocol[14].slot_type==3 && !port_protocol[15].superspeed);
    assert(ss_action(6u<<5)==SS_WARM && ss_action(10u<<5)==SS_WARM);
    assert(ss_action(7u<<5)==SS_WAIT && ss_action(0)==SS_EMPTY);
    assert(ss_action(PORT_CONNECT)==SS_HOT);
    assert(ss_action(PORT_ENABLE|PORT_CONNECT)==SS_READY);
    struct xhci_trb slots[256] = {0};
    struct xhci_ring ring = {.virt = slots, .idx = 254, .cycle = 1};
    ring_push(&ring, 0, 0, 4096, (TRB_NORMAL << 10) | TRB_CHAIN);
    assert(slots[255].control == ((TRB_LINK << 10) | 2 | TRB_CHAIN | 1));
    assert(ring.idx == 0 && ring.cycle == 0);
    for (unsigned i = 0; i < 255; i++)
        ring_push(&ring, 0, 0, 512, (TRB_NORMAL << 10) | (1u << 5));
    assert(slots[255].control == ((TRB_LINK << 10) | 2));
    assert(ring.idx == 0 && ring.cycle == 1);
    return 0;
}
