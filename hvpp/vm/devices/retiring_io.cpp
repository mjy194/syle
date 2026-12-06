#include "retiring_io.h"
extern "C" {
#include "../../../hv/core/firmware_vm_backing.h"
}
bool syle_retiring_io(struct firmware_vm *vm,uint64_t rip,uint64_t q,uint64_t len,bool *handled,const struct syle_retiring_io_ops *ops){
 *handled=true;
 if(!len||len>15||rip>UINT64_MAX-len)return false;
 unsigned port=(unsigned)((q>>16)&0xffff);
 if(port==0xcfb)return ops->probe(rip,q,(unsigned)len);
 if(port==0xcf9)return ops->reset(rip,q,(unsigned)len);
 if(port==0x64){
  /* Ordinary keyboard status/commands still belong to the PS/2 controller. */
  if(!ops->ps2||(!(q&8)&&(uint8_t)vm->bsp.native.gpr[0]==0xfe))
   return ops->reset(rip,q,(unsigned)len);
 }
 if(ops->port(vm,(uint16_t)port))return ops->disk(rip,q,(unsigned)len,false);
 if(vm->devices->state->disk_attached && port>=0xcfc&&port<=0xcff&&
    (vm->devices->state->pci.pci.address&0x80ffff00)==0x80001800)
  return ops->disk(rip,q,(unsigned)len,true);
 *handled=false;return false;
}
bool syle_ap_disk_config(struct firmware_vm *vm,uint64_t *g,uint64_t ip,uint64_t q,unsigned len,
                          bool (*disk)(struct firmware_vm *,uint64_t *,uint64_t,uint64_t,unsigned,bool),
                          bool (*pm)(void *,const void *),const void *request){
 if(vm->devices->state->disk_attached)return disk(vm,g,ip,q,len,true);
 return pm(vm,request);
}
