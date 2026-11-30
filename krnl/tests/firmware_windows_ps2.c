#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
static struct {uint64_t reference;} active_apic;
static struct {bool active;struct {struct {uint32_t low;} pins[24];} io;} windows_irq;
static uint8_t status,data,last_byte;
static uint16_t last_port;
static unsigned writes;
static bool line[24];
static uint8_t win_ps2_in(uint16_t port){
 if(port==0x64)return status;
 assert(port==0x60);status=0;return data;
}
static void win_ps2_out(uint16_t port,uint8_t byte){
 assert(port==0x60||port==0x64);last_port=port;last_byte=byte;writes++;
}
static bool wr(unsigned field,uint64_t value){return field==0x681e&&value==2;}
static bool win_irq_line(unsigned pin,bool high){line[pin]=high;return true;}
static bool usb_present,usb_ready;
static bool syle_xhci_mouse_present(void){return usb_present;}
static bool syle_xhci_mouse_read(uint8_t r[3]){
 if(!usb_ready)return false;
 usb_ready=false;r[0]=1;r[1]=254;r[2]=5;return true;
}
#define SYLE_BOOT_PERF
#include "../../m2/platform/krnl/firmware_windows_ps2.inc"
static uint8_t io(unsigned port,bool input,uint8_t byte){
 uint64_t regs[]={UINT64_C(0x123400)|byte};
 assert(win_ps2_io(regs,0,((uint64_t)port<<16)|0x40|(input?8:0),2));
 assert((regs[0]>>8)==0x1234);return regs[0];
}
int main(void){
 win_ps2_reset();windows_irq.active=true;
 io(0x64,false,0x60);io(0x60,false,0x47);
 assert(last_port==0x60&&last_byte==0x44);
 io(0x64,false,0x20);assert(io(0x64,true,0)&1);assert(io(0x60,true,0)==0x47);
 unsigned before=writes;
 io(0x64,false,0xd1);io(0x60,false,0);io(0x64,false,0xfe);
 assert(writes==before);
 io(0x64,false,0xd4);io(0x60,false,0xf4);
 assert(writes==before+2&&last_port==0x60&&last_byte==0xf4);
 status=0x21;data=0xfa;active_apic.reference=10000;
 assert(win_ps2_poll()&&line[12]&&!line[1]);
 assert(io(0x60,true,0)==0xfa&&!line[12]);
 assert(win_ps2.key_reads==0&&win_ps2.key_ready==0);
 status=1;data=0x1c;assert(win_ps2_poll()&&line[1]&&!line[12]);
 assert(io(0x60,true,0)==0x1c&&!line[1]);
 assert(win_ps2.key_ready==1&&win_ps2.key_reads==1&&win_ps2.last_key_ref==10000);
 windows_irq.io.pins[1].low=0x10000;status=1;
 assert(win_ps2_poll()&&!line[1]);
 windows_irq.io.pins[1].low=0;active_apic.reference+=10000;
 assert(win_ps2_poll()&&line[1]);
 uint64_t g[]={0};before=writes;
 assert(!win_ps2_io(g,0,0x640011,2)&&writes==before);
 usb_present=true;win_ps2_reset();
 io(0x64,false,0x60);io(0x60,false,0x47);
 io(0x64,false,0xd4);io(0x60,false,0xff);
 assert(io(0x60,true,0)==0xfa && io(0x60,true,0)==0xaa && io(0x60,true,0)==0);
 io(0x64,false,0xd4);io(0x60,false,0xf4);assert(io(0x60,true,0)==0xfa);
 usb_ready=true;assert(win_ps2_poll() && line[12]);
 assert((io(0x64,true,0)&0x21)==0x21);
 assert(io(0x60,true,0)==0x39 && io(0x60,true,0)==254 && io(0x60,true,0)==251);
 puts("Windows PS/2 controller replies, data routing, IRQ masking, reset isolation PASS");
}
