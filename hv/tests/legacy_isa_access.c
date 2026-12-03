#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../../hvpp/vm/devices/legacy_isa.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct lpd_domain device,cpu;
static unsigned writes;
static bool fail_write,inspect_write;
static struct lpd_domain unpublished;
static uint64_t *pending_g,pending_rax;
static bool retire(void *ctx,uint32_t field,uint64_t value){assert(!ctx&&field==0x681e&&value==0x1001);if(inspect_write){assert(!memcmp(&cpu,&unpublished,sizeof cpu)&&pending_g[0]==pending_rax);}
 writes++;return !fail_write;}
static void access_port(unsigned port,bool input,uint8_t byte,uint64_t tick){
 uint8_t value=byte;unsigned before=writes;bool pit=port==0x40||port==0x43,uart=port>=0x3f8;
 assert(uart?lpd_uart_access(&device,port,!input,&value):pit?lpd_pit_access(&device,tick,port,!input,&value):lpd_pic_access(&device,port,!input,&value,0));
 assert(writes==before);
 uint64_t g[15]={0x1200|byte};g[3]=port;
 uint64_t q=((uint64_t)port<<16)|(input?8:0);
 unpublished=cpu;pending_g=g;pending_rax=g[0];inspect_write=true;
 assert(uart?lpd_uart_io(&cpu,g,0x1000,q,1,0,retire):pit?lpd_pit_io(&cpu,g,0x1000,q,1,tick,0,retire):lpd_ports(&cpu,g,0x1000,q,1,0,0,retire));
 inspect_write=false;
 assert(writes==before+1&&g[0]==(UINT64_C(0x1200)|(input?value:byte)));
 assert(!memcmp(&device.master,&cpu.master,sizeof device.master));
 assert(!memcmp(&device.slave,&cpu.slave,sizeof device.slave));
 assert(!memcmp(&device.timer,&cpu.timer,sizeof device.timer));
 assert(!memcmp(&device.uart.uart,&cpu.uart.uart,sizeof device.uart.uart)&&device.uart_fraction==cpu.uart_fraction);
 assert(lpd_valid(&device)&&lpd_valid(&cpu));
}
int main(void){
 assert(lpd_init_sources(&device,1,49)&&lpd_init_sources(&cpu,1,49));
 const unsigned ports[]={0x20,0x21,0x21,0x21,0x21,0xa0,0xa1,0xa1,0xa1,0xa1};
 const uint8_t values[]={17,48,4,1,255,17,56,2,1,255};
 for(unsigned i=0;i<10;i++)access_port(ports[i],false,values[i],0);
 access_port(0x21,true,0,0);access_port(0xa1,true,0,0);
 access_port(0x43,false,0x34,0);access_port(0x40,false,16,0);access_port(0x40,false,0,0);
 access_port(0x43,false,0,5);access_port(0x40,true,0,5);access_port(0x40,true,0,5);
 access_port(0x3fb,false,0x80,0);access_port(0x3f8,false,1,0);access_port(0x3f9,false,0,0);
 access_port(0x3fb,false,3,0);access_port(0x3fa,false,1,0);access_port(0x3f9,false,3,0);
 access_port(0x3f8,false,0x41,0);access_port(0x3fa,true,0,0);access_port(0x3fd,true,0,0);
 bool accepted;assert(lpd_send(&device,0x55,&accepted)&&accepted);assert(lpd_send(&cpu,0x55,&accepted)&&accepted);
 access_port(0x3f8,true,0,0);access_port(0x3fe,true,0,0);
 struct lpd_domain before=device;uint8_t byte=0x55;
 assert(!lpd_pic_access(&device,0x22,true,&byte,0)&&byte==0x55&&!memcmp(&device,&before,sizeof before));
 assert(!lpd_pit_access(&device,4,0x40,false,&byte)&&byte==0x55&&!memcmp(&device,&before,sizeof before));
 assert(!lpd_pic_access(&device,0x20,true,0,0)&&!lpd_pit_access(&device,5,0x40,false,0));
 for(unsigned pit=0;pit<2;pit++){
  before=cpu;uint64_t g[15]={0x1255};g[3]=pit?0x40:0xa1;uint64_t q=(g[3]<<16)|8;fail_write=true;
  assert(!(pit?lpd_pit_io(&cpu,g,0x1000,q,1,5,0,retire):lpd_ports(&cpu,g,0x1000,q,1,0,0,retire)));
  assert(g[0]==0x1255&&!memcmp(&cpu,&before,sizeof before));
 }
 for(unsigned input=0;input<2;input++){
  bool accepted;fail_write=true;
  assert(lpd_send(&cpu,0x65,&accepted)&&accepted);before=cpu;
  uint64_t g[15]={0x1241};g[3]=0x3f8;unsigned count=writes;
  assert(!lpd_uart_io(&cpu,g,0x1000,UINT64_C(0x3f80000)|(input?8:0),1,0,retire));
  assert(writes==count+1&&g[0]==0x1241&&!memcmp(&cpu,&before,sizeof before));
 }
 fail_write=false;uint64_t g[15]={0};g[3]=0x3f8;unsigned count=writes;before=cpu;
 assert(!lpd_uart_io(&cpu,g,0x1000,UINT64_C(0x3f80040),2,0,retire)&&writes==count&&!memcmp(&cpu,&before,sizeof before));
 byte=0x55;assert(!lpd_uart_access(&cpu,0x3f7,true,&byte)&&byte==0x55&&!memcmp(&cpu,&before,sizeof before));
 puts("ISA device accesses: PIC/PIT/UART parity, no CPU writes, rejected-state preservation and retirement failure PASS");
}
