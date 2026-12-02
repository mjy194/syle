#include "../include/syle/host_pointer.h"
#include "virtio_blk/xhci_bot.h"
bool host_pointer_present(void){return syle_xhci_mouse_present();}
bool host_pointer_read(struct host_pointer_sample *out){
 uint8_t report[3];
 if(!out||!syle_xhci_mouse_read(report))return false;
 *out=(struct host_pointer_sample){report[0]&7,(int8_t)report[1],(int8_t)report[2]};
 return true;
}
