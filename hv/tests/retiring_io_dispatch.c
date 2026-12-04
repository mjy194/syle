#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state devices;
static struct firmware_vm firmware_vm={.devices={.state=&devices}};
static unsigned target,calls;
static bool accept=true;
static bool record(unsigned kind,uint64_t rip,uint64_t q,unsigned len){
 (void)q;assert(rip==0x1000&&len==1);target=kind;calls++;return accept;
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){return record(1,rip,q,len);}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){return record(2,rip,q,len);}
static bool disk_port(const struct firmware_vm *vm,uint16_t port){assert(vm==&firmware_vm);return port>=0xc000&&port<0xc040;}
static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){return record(config?4:3,rip,q,len);}
#include "adapter.inc"
static void check(unsigned port,bool input,unsigned expected){
 for(unsigned failure=0;failure<2;failure++){
  bool handled=false;calls=target=0;accept=!failure;
  bool ok=dispatch_retiring_io(0x1000,((uint64_t)port<<16)|(input?8:0),1,&handled);
  assert(handled==(expected!=0)&&calls==(expected!=0)&&target==expected);
  assert(ok==(expected!=0&&!failure));
 }
}
int main(void){
 check(0xcfb,false,1);check(0xcfb,true,1);
 check(0xcf9,false,2);check(0xcf9,true,2);
 firmware_vm.bsp.native.gpr[0]=0xfe;check(0x64,false,2);
#ifdef SYLE_WINDOWS_GUEST
 check(0x64,true,0);firmware_vm.bsp.native.gpr[0]=0x20;check(0x64,false,0);
#else
 check(0x64,true,2);firmware_vm.bsp.native.gpr[0]=0x20;check(0x64,false,2);
#endif
 check(0x60,false,0);check(0x70,true,0);check(0x80,false,0);check(0x3f8,false,0);
 check(0xc000,false,3);check(0xc03f,true,3);check(0xc040,true,0);
 firmware_vm.devices.state->pci.pci.address=0x80001810;
 for(unsigned port=0xcfc;port<=0xcff;port++)check(port,true,4);
 firmware_vm.devices.state->pci.pci.address=0x80003810;check(0xcfc,true,0);
 firmware_vm.devices.state->pci.pci.address=0x80001010;check(0xcfc,true,0);
 firmware_vm.devices.state->pci.pci.address=0x1810;check(0xcfc,true,0);
 bool handled=false;calls=0;
 assert(!dispatch_retiring_io(0x1000,UINT64_C(0xcf9)<<16,0,&handled)&&handled&&!calls);
 assert(!dispatch_retiring_io(0x1000,UINT64_C(0xcf9)<<16,UINT64_C(1)<<32,&handled)&&handled&&!calls);
 assert(!dispatch_retiring_io(UINT64_MAX,UINT64_C(0xcf9)<<16,1,&handled)&&handled&&!calls);
 puts("retiring I/O dispatch: precise device ownership, keyboard/other-port fallback, rejection propagation and length bounds PASS");
}
