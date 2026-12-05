#include "../../hv/core/firmware_interrupts.h"
#include "../../hvpp/vm/devices/ioapic_state.h"
#include "../../hvpp/vm/devices/ps2.h"
#include "../../hvpp/vm/devices/ps2_controller.h"
#include "../../include/syle/host_pointer.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
static struct test_device_state {struct ps2_controller_state ps2;struct routed_ioapic_state ioapic;} device_state;
static struct test_devices_backing {struct test_device_state *state;} devices_backing={.state=&device_state};
static struct {struct firmware_interrupt_runtime interrupts;struct {struct {uint64_t reference;} firmware_apic;} bsp;struct test_devices_backing *devices;} firmware_vm={.devices=&devices_backing};
static uint8_t status,data,last_byte;
static uint16_t last_port;
static unsigned writes,fail_write;
static bool line[24];
static uint8_t win_ps2_in(uint16_t port){
 if(port==0x64)return status;
 assert(port==0x60);status=0;return data;
}
static bool win_ps2_out(uint16_t port,uint8_t byte){
 assert(port==0x60||port==0x64);last_port=port;last_byte=byte;writes++;return writes!=fail_write;
}
static unsigned retirements,fail_pin;
static bool fail_retirement;
static bool wr(unsigned field,uint64_t value){retirements++;return !fail_retirement&&field==0x681e&&value==2;}
static bool firmware_irq_line(void *vm,unsigned pin,bool high){assert(vm==&firmware_vm);line[pin]=high;return pin!=fail_pin;}
static bool usb_present,usb_ready;
bool host_pointer_present(void){return usb_present;}
bool host_pointer_read(struct host_pointer_sample *r){
 if(!usb_ready)return false;
 usb_ready=false;*r=(struct host_pointer_sample){1,-2,5};return true;
}
#include "../../hvpp/vm/devices/ps2_runtime.h"
static void win_ps2_reset(void){ps2_controller_reset(&device_state.ps2);}
static uint8_t read_host(void *ctx,uint16_t port){assert(ctx==&firmware_vm);return win_ps2_in(port);}
static bool write_host(void *ctx,uint16_t port,uint8_t value){assert(ctx==&firmware_vm);return win_ps2_out(port,value);}
static bool pointer_present(void *ctx){assert(ctx==&firmware_vm);return host_pointer_present();}
static bool pointer_read(void *ctx,struct ps2_motion *motion){
 assert(ctx==&firmware_vm);return syle_ps2_pointer_motion(motion,host_pointer_read);
}
static bool clear_irqs(void *ctx){
 assert(ctx==&firmware_vm);
 return !firmware_vm.interrupts.active||(firmware_irq_line(ctx,1,false)&&firmware_irq_line(ctx,12,false));
}
static bool irq_masked(void *ctx,unsigned pin){
 assert(ctx==&firmware_vm);
 return (device_state.ioapic.io.pins[pin].low&0x10000)!=0;
}
static const struct ps2_controller_ops ops={&firmware_vm,read_host,write_host,pointer_present,pointer_read,clear_irqs};
static bool win_ps2_poll(void){
 return syle_ps2_runtime_poll(&device_state.ps2,&ops,firmware_vm.bsp.firmware_apic.reference,
  true,&firmware_vm,irq_masked,firmware_irq_line);
}
static bool win_ps2_io(uint64_t *g,uint64_t ip,uint64_t q,unsigned len){
 return syle_ps2_runtime_io(&device_state.ps2,&ops,firmware_vm.bsp.firmware_apic.reference,true,g,ip,q,len,wr);
}
static uint8_t io(unsigned port,bool input,uint8_t byte){
 uint64_t regs[]={UINT64_C(0x123400)|byte};
 assert(win_ps2_io(regs,0,((uint64_t)port<<16)|0x40|(input?8:0),2));
 assert((regs[0]>>8)==0x1234);return regs[0];
}
int main(void){
 win_ps2_reset();firmware_vm.interrupts.active=true;
 io(0x64,false,0x60);io(0x60,false,0x47);
 assert(last_port==0x60&&last_byte==0x44);
 io(0x64,false,0x20);assert(io(0x64,true,0)&1);assert(io(0x60,true,0)==0x47);
 unsigned before=writes;
 io(0x64,false,0xd1);io(0x60,false,0);io(0x64,false,0xfe);
 assert(writes==before);
 io(0x64,false,0xd4);io(0x60,false,0xf4);
 assert(writes==before+2&&last_port==0x60&&last_byte==0xf4);
 status=0x21;data=0xfa;firmware_vm.bsp.firmware_apic.reference=10000;
 assert(win_ps2_poll()&&line[12]&&!line[1]);
 assert(io(0x60,true,0)==0xfa&&!line[12]);
 assert(firmware_vm.devices->state->ps2.key_reads==0&&firmware_vm.devices->state->ps2.key_ready==0);
 status=1;data=0x1c;assert(win_ps2_poll()&&line[1]&&!line[12]);
 assert(io(0x60,true,0)==0x1c&&!line[1]);
 assert(firmware_vm.devices->state->ps2.key_ready==1&&firmware_vm.devices->state->ps2.key_reads==1&&firmware_vm.devices->state->ps2.last_key_ref==10000);
 firmware_vm.devices->state->ioapic.io.pins[1].low=0x10000;status=1;
 assert(win_ps2_poll()&&!line[1]);
 firmware_vm.devices->state->ioapic.io.pins[1].low=0;firmware_vm.bsp.firmware_apic.reference+=10000;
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
 struct ps2_controller_state other=firmware_vm.devices->state->ps2;
 ps2_controller_reset(&other);
 assert(other.mode==0x30&&other.output==3&&other.rate==100&&other.resolution==2);
 assert(!other.buttons&&!other.aux_count&&!other.streaming&&!other.key_reads);
 assert(firmware_vm.devices->state->ps2.buttons==1&&firmware_vm.devices->state->ps2.streaming);
 win_ps2_reset();
 assert(!firmware_vm.devices->state->ps2.buttons&&!firmware_vm.devices->state->ps2.aux_count);
 assert(!firmware_vm.devices->state->ps2.streaming&&!firmware_vm.devices->state->ps2.key_pending);
 io(0x64,false,0xd2);io(0x60,false,0x5a);
 unsigned retired=retirements;uint64_t failed_g[]={0x123400};
 fail_pin=12;
 assert(!win_ps2_io(failed_g,0,((uint64_t)0x60<<16)|0x48,2));
 assert(retirements==retired&&failed_g[0]==0x123400&&!firmware_vm.devices->state->ps2.reply_status);
 fail_pin=0;win_ps2_reset();
 io(0x64,false,0xd2);io(0x60,false,0x6b);
 fail_retirement=true;
 assert(!win_ps2_io(failed_g,0,((uint64_t)0x60<<16)|0x48,2));
 assert(failed_g[0]==0x12346b&&!firmware_vm.devices->state->ps2.reply_status);
 fail_retirement=false;win_ps2_reset();
 for(unsigned point=1;point<=2;point++){
  win_ps2_reset();status=0;fail_write=writes+point;retired=retirements;
  assert(!win_ps2_io(failed_g,0,((uint64_t)0x64<<16)|0x48,2));
  assert(writes==fail_write&&retirements==retired&&!firmware_vm.devices->state->ps2.initialized);
  fail_write=0;
 }
 for(unsigned point=1;point<=2;point++){
  win_ps2_reset();usb_present=false;
  io(0x64,false,0xd4);failed_g[0]=0xf4;retired=retirements;fail_write=writes+point;
  assert(!win_ps2_io(failed_g,0,((uint64_t)0x60<<16)|0x40,2));
  assert(writes==fail_write&&retirements==retired&&firmware_vm.devices->state->ps2.pending==0xd4);
  fail_write=0;
 }
 puts("Windows PS/2 controller replies, data routing, IRQ masking, reset isolation PASS");
}
