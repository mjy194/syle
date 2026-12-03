#include "../include/syle/host_pointer.h"
#include "../hvpp/vm/devices/ps2_controller.h"
static void win_ps2_reset(void){ps2_controller_reset(&firmware_vm.devices.state->ps2);}
static uint8_t ps2_read_host(void *ctx,uint16_t port){(void)ctx;return win_ps2_in(port);}
static bool ps2_write_host(void *ctx,uint16_t port,uint8_t value){(void)ctx;return win_ps2_out(port,value);}
static bool ps2_pointer_present(void *ctx){(void)ctx;return host_pointer_present();}
static bool ps2_pointer_read(void *ctx,struct ps2_motion *motion){
 (void)ctx;struct host_pointer_sample sample;
 if(!host_pointer_read(&sample))return false;
 *motion=(struct ps2_motion){sample.buttons,sample.dx,-(int)sample.dy};return true;
}
static bool ps2_clear_irqs(void *ctx){
 (void)ctx;return !firmware_vm.interrupts.active||(firmware_irq_line(&firmware_vm,1,false)&&firmware_irq_line(&firmware_vm,12,false));
}
static const struct ps2_controller_ops ps2_ops={0,ps2_read_host,ps2_write_host,ps2_pointer_present,ps2_pointer_read,ps2_clear_irqs};
static bool win_ps2_poll(void){
 bool observe=false;
#ifdef SYLE_BOOT_PERF
 observe=true;
#endif
 uint8_t levels;
 if(!ps2_controller_poll(&firmware_vm.devices.state->ps2,&ps2_ops,firmware_vm.bsp.firmware_apic.reference,
                         10000,observe,&levels))return true;
 for(unsigned device=0;device<2;device++){
  unsigned pin=device?12:1;
  bool ready=(levels&(1u<<device))&&!(firmware_vm.devices.state->ioapic.io.pins[pin].low&0x10000);
  if(!firmware_irq_line(&firmware_vm,pin,ready))return false;
 }
 return true;
}
static bool win_ps2_io(uint64_t *g,uint64_t ip,uint64_t q,unsigned len){
 unsigned port=q>>16;uint8_t value=g[0];
 if((port!=0x60&&port!=0x64)||(q&0xffb7)||!len||len>3||ip>UINT64_MAX-len)return false;
 bool observe=false;
#ifdef SYLE_BOOT_PERF
 observe=true;
#endif
 if(!ps2_controller_access(&firmware_vm.devices.state->ps2,&ps2_ops,port,(q&8)!=0,&value,
                           firmware_vm.bsp.firmware_apic.reference,observe))return false;
 if(q&8)g[0]=(g[0]&~UINT64_C(255))|value;
 return wr(0x681e,ip+len);
}
