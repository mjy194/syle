#include "../../hvpp/vm/devices/retiring_io.h"
#include "../../hvpp/mach/boot_storage.h"
#include "firmware_vm_fixture.h"
#include "../../hvpp/mach/umach.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state devices;
VM_TEST_FIXTURE(firmware_vm,&devices);
static unsigned target,calls;
static bool accept=true;
static bool record(unsigned kind,uint64_t rip,uint64_t q,unsigned len){
 (void)q;assert(rip==0x1000&&len==1);target=kind;calls++;return accept;
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){return record(1,rip,q,len);}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){return record(2,rip,q,len);}
static bool disk_port(const struct firmware_vm *vm,uint16_t port){assert(vm==&firmware_vm);return vm->devices->state->disk_attached&&port>=0xc000&&port<0xc040;}
static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){return record(config?4:3,rip,q,len);}
static bool dispatch_retiring_io(uint64_t rip,uint64_t q,uint64_t len,bool *handled){
 const struct syle_retiring_io_ops ops={
  .probe=persistent_config_probe,.reset=persistent_reset,.port=disk_port,.disk=disk_dispatch,
#ifdef SYLE_WINDOWS_GUEST
  .ps2=true,
#endif
 };
 return syle_retiring_io(&firmware_vm,rip,q,len,handled,&ops);
}
static void check(unsigned port,bool input,unsigned expected){
 for(unsigned failure=0;failure<2;failure++){
  bool handled=false;calls=target=0;accept=!failure;
  bool ok=dispatch_retiring_io(0x1000,((uint64_t)port<<16)|(input?8:0),1,&handled);
  assert(handled==(expected!=0)&&calls==(expected!=0)&&target==expected);
  assert(ok==(expected!=0&&!failure));
 }
}
static firmware_disk_device disk;
static bool nvme_present, can_select;
static unsigned select_calls, abort_calls;
static bool pci_pt_has_nvme(void){return nvme_present;}
bool syle_uefi_machine_select_storage(enum syle_storage_backend backend){
 assert(backend==SYLE_STORAGE_PASSTHROUGH_NVME);
 ++select_calls;return can_select;
}
void vfr_abort(struct vfr *ram){
 assert(ram==&firmware_vm.devices->disk_ram&&ram->active);
 ++abort_calls;ram->active=false;
}
void log_text(const char *s){assert(s);}
static bool fmg_select_storage(struct firmware_vm *vm){
 return syle_uefi_select_boot_storage(pci_pt_has_nvme(),&vm->devices->disk_ram,
          vm->devices->disk?&vm->devices->disk->bar:NULL,vm->devices->disk?&vm->devices->disk->command:NULL,
          &vm->devices->state->disk_attached,log_text);
}

enum { VM_PIO_DISK_CONFIG, VM_PIO_PCI_PM };
static bool disk_cpu_io(struct firmware_vm *vm,uint64_t *g,uint64_t ip,uint64_t q,unsigned len,bool config){
 (void)g;assert(vm==&firmware_vm&&config);return record(4,ip,q,len);
}
struct test_pm { uint64_t ip,q; unsigned len; };
static bool test_pm_cb(void *ctx,const void *request){
 assert(ctx==&firmware_vm);
 const struct test_pm *r=request;
 return record(5,r->ip,r->q,r->len);
}
static bool ap_disk_config(int device,uint64_t *g,uint64_t ip,uint64_t q,unsigned len){
 switch(device){
 case VM_PIO_DISK_CONFIG:{
  const struct test_pm pm={ip,q,len};
  return syle_ap_disk_config(&firmware_vm,g,ip,q,len,disk_cpu_io,test_pm_cb,&pm);
 }
 case VM_PIO_PCI_PM:return record(5,ip,q,len);
 default:return false;
 }
}
static void test_storage(void){
 firmware_vm.devices->disk=&disk;
 disk.bar=0xc000;disk.command=1;
 firmware_vm.devices->disk_ram.active=true;
 firmware_vm.devices->state->disk_attached=true;
 assert(fmg_select_storage(&firmware_vm)); /* Legacy fallback; no selection or detach. */
 assert(!select_calls&&!abort_calls&&firmware_vm.devices->disk_ram.active);
 assert(disk.bar==0xc000&&disk.command==1&&firmware_vm.devices->state->disk_attached);
 nvme_present=true;
 assert(!fmg_select_storage(&firmware_vm)); /* Failure must leave existing transport alone. */
 assert(select_calls==1&&!abort_calls&&disk.bar==0xc000&&firmware_vm.devices->state->disk_attached);
 can_select=true;
 for(unsigned pass=0;pass<2;pass++){ /* Newly prepared or re-bound after retained restart. */
  firmware_vm.devices->disk_ram.active=true;
  firmware_vm.devices->state->disk_attached=true;
  disk.bar=0xc000;disk.command=1;
  calls=target=0;accept=true;
  assert(ap_disk_config(VM_PIO_DISK_CONFIG,NULL,0x1000,0,1)&&calls==1&&target==4);
  assert(fmg_select_storage(&firmware_vm));
  assert(select_calls==pass+2&&abort_calls==pass+1);
  assert(!firmware_vm.devices->state->disk_attached&&!firmware_vm.devices->disk_ram.active&&!disk.bar&&!disk.command);
  calls=target=0;
  assert(ap_disk_config(VM_PIO_DISK_CONFIG,NULL,0x1000,0,1)&&calls==1&&target==5);
 }
}
int main(void){
 test_storage();
 check(0xcfb,false,1);check(0xcfb,true,1);
 check(0xcf9,false,2);check(0xcf9,true,2);
 firmware_vm.bsp.native.gpr[0]=0xfe;check(0x64,false,2);
#ifdef SYLE_WINDOWS_GUEST
 check(0x64,true,0);firmware_vm.bsp.native.gpr[0]=0x20;check(0x64,false,0);
#else
 check(0x64,true,2);firmware_vm.bsp.native.gpr[0]=0x20;check(0x64,false,2);
#endif
 check(0x60,false,0);check(0x70,true,0);check(0x80,false,0);check(0x3f8,false,0);
 firmware_vm.devices->state->disk_attached=true;
 check(0xc000,false,3);check(0xc03f,true,3);check(0xc040,true,0);
 firmware_vm.devices->state->pci.pci.address=0x80001810;
 for(unsigned port=0xcfc;port<=0xcff;port++)check(port,true,4);
 firmware_vm.devices->state->disk_attached=false;
 for(unsigned port=0xcfc;port<=0xcff;port++){check(port,true,0);check(port,false,0);}
 check(0xc000,false,0);check(0xc03f,true,0);
 firmware_vm.devices->state->disk_attached=true;
 firmware_vm.devices->state->pci.pci.address=0x80003810;check(0xcfc,true,0);
 firmware_vm.devices->state->pci.pci.address=0x80001010;check(0xcfc,true,0);
 firmware_vm.devices->state->pci.pci.address=0x1810;check(0xcfc,true,0);
 bool handled=false;calls=0;
 assert(!dispatch_retiring_io(0x1000,UINT64_C(0xcf9)<<16,0,&handled)&&handled&&!calls);
 assert(!dispatch_retiring_io(0x1000,UINT64_C(0xcf9)<<16,UINT64_C(1)<<32,&handled)&&handled&&!calls);
 assert(!dispatch_retiring_io(UINT64_MAX,UINT64_C(0xcf9)<<16,1,&handled)&&handled&&!calls);
 puts("retiring I/O dispatch: precise device ownership, keyboard/other-port fallback, rejection propagation and length bounds PASS");
}
