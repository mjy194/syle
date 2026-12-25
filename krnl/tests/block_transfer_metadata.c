#include <assert.h>
#include <stdio.h>
#include "../devices/virtio_blk/ata_identify.h"
#include "../devices/virtio_blk/usb_transfer_contract.h"

int main(void) {
    /* Accepted native and 512e identify forms, plus the published legacy
     * ATA5 fixed-size format. No I/O port instructions in this fixture. */
    uint16_t id[256]={0};
    id[106]=0x4000; assert(ata_identify_logical_512(id));
    id[106]=0x6003; assert(ata_identify_logical_512(id));
    id[106]=0; id[80]=0x00f0; id[81]=0x0016;
    assert(ata_identify_logical_512(id));

    /* Ordinary successful block transfer and an unconsumed SCSI inquiry
     * response ending at an allowed shorter optional data length. */
    uint32_t actual=0;
    uint8_t status=0xff;
    const uint8_t full[13]={0x55,0x53,0x42,0x53,9,0,0,0,0,0,0,0,0};
    assert(xhci_transfer_bytes(CC_SUCCESS,0,4096,false,&actual)&&actual==4096);
    assert(bot_csw_status(full,9,4096,actual,false,&status)&&status==0);
    const uint8_t inquiry[13]={0x55,0x53,0x42,0x53,10,0,0,0,4,0,0,0,0};
    assert(xhci_transfer_bytes(CC_SHORT_PKT,4,36,true,&actual)&&actual==32);
    assert(bot_csw_status(inquiry,10,36,actual,true,&status)&&status==0);
    assert(xhci_transfer_bytes(CC_SUCCESS,0,36,true,&actual)&&actual==36);
    assert(bot_csw_status(inquiry,10,36,actual,true,&status)&&status==0);
    puts("block transfer metadata: 512-byte ATA and normal exact/variable xHCI receipts PASS");
}
