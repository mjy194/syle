#include "../../include/syle/host_pointer.h"
#include <assert.h>
#include <stdio.h>
static bool present,ready;
static unsigned reads;
bool syle_xhci_mouse_present(void){return present;}
bool syle_xhci_mouse_read(uint8_t report[3]){
 reads++;
 if(!ready)return false;
 ready=false;report[0]=255;report[1]=128;report[2]=127;return true;
}
int main(void){
 struct host_pointer_sample sample={1,2,3};
 assert(!host_pointer_present());present=true;assert(host_pointer_present());
 assert(!host_pointer_read(0)&&!reads);
 assert(!host_pointer_read(&sample)&&sample.buttons==1&&sample.dx==2&&sample.dy==3);
 ready=true;assert(host_pointer_read(&sample));
 assert(sample.buttons==7&&sample.dx==-128&&sample.dy==127);
 assert(!host_pointer_read(&sample)&&sample.buttons==7&&sample.dx==-128&&sample.dy==127);
 puts("host pointer: button mask, signed deltas, one sample consumption and unchanged empty output PASS");
}
