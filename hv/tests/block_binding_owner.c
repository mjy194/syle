#include "../../hvpp/vm/persistent_runtime.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,0); VM_TEST_FIXTURE(b,0);
#ifdef SYLE_BOOT_PERF
static struct host_block_binding boot_store;
#endif
static bool init_ok=true,close_ok;
static unsigned binds,takes,initializations,closes;
static struct host_block_binding *selected;
static bool close_callback(void){return true;}
static bool executor(void (*work)(void*),void *context){(void)work;(void)context;return true;}
bool host_block_bind(struct host_block_binding *binding){
 binds++;assert(!binding->store.sectors);
 binding->store.sectors=100;binding->store.ctx=binding;
 binding->close=close_callback;binding->service=executor;return true;
}
bool host_block_take(struct host_block_binding *destination,struct host_block_binding *source){
 takes++;assert(!destination->store.sectors&&source->store.sectors);
 if(source->pending||source->servicing)return false;
 *destination=*source;*source=(struct host_block_binding){0};return true;
}
bool host_block_close(struct host_block_binding *binding){
 closes++;selected=binding;if(close_ok)*binding=(struct host_block_binding){0};return close_ok;
}
bool vrwt_init(struct vrwt *disk,struct vro_io io,struct vrw_store store){
 (void)io;initializations++;
 assert(disk==a.devices->disk||disk==b.devices->disk);
 assert(store.sectors==100&&store.ctx==(disk==a.devices->disk?(void*)&a.devices->backing:(void*)&b.devices->backing));
 return init_ok;
}
static bool persistent_init(struct firmware_vm *vm,struct vro_io io,const uint8_t *seed,size_t size,bool retain){
 const struct syle_persistent_block_ops ops={host_block_bind,host_block_take,host_block_close,vrwt_init};
#ifdef SYLE_BOOT_PERF
 return syle_persistent_init(&vm->devices->backing,vm->devices->disk,io,seed,size,retain,&boot_store,true,&ops);
#else
 return syle_persistent_init(&vm->devices->backing,vm->devices->disk,io,seed,size,retain,0,false,&ops);
#endif
}
static bool persistent_store_close(struct firmware_vm *vm){
 const struct syle_persistent_block_ops ops={.close=host_block_close};
 return syle_persistent_store_close(&vm->devices->backing,&ops);
}
static bool prepare(struct firmware_vm *vm,bool retain){
 static const uint8_t seed=0;
 return persistent_init(vm,(struct vro_io){0},&seed,64u*1024u*1024u,retain);
}
int main(void){
 firmware_vm_bind_devices(&a,&a_devices);firmware_vm_bind_devices(&b,&b_devices);
 assert(prepare(&a,false)&&binds==1&&initializations==1);
 assert(!b.devices->backing.store.sectors);
#ifdef SYLE_BOOT_PERF
 assert(a.devices->disk->deferred);
#endif
 assert(prepare(&a,true)&&binds==1&&initializations==2);
 a.devices->backing.pending=true;
 assert(!prepare(&a,true)&&initializations==2);
 a.devices->backing.pending=false;a.devices->backing.servicing=true;
 assert(!prepare(&a,true)&&initializations==2);
 a.devices->backing.servicing=false;
 init_ok=false;assert(!prepare(&a,true)&&a.devices->backing.store.sectors==100);
 assert(!persistent_store_close(&a)&&selected==&a.devices->backing&&a.devices->backing.close);
 assert(!b.devices->backing.close);
 close_ok=true;assert(persistent_store_close(&a)&&!a.devices->backing.store.sectors&&closes==2);
 init_ok=true;
#ifdef SYLE_BOOT_PERF
 boot_store=(struct host_block_binding){.store={.sectors=100,.ctx=&b.devices->backing},.close=close_callback,.service=executor};
 boot_store.pending=true;assert(!prepare(&b,false)&&takes==1&&!b.devices->backing.close);
 boot_store.pending=false;init_ok=false;
 assert(!prepare(&b,false)&&takes==2&&binds==1);
 assert(!boot_store.close&&!boot_store.store.sectors&&b.devices->backing.store.sectors==100);
 assert(!a.devices->backing.store.sectors);
 assert(persistent_store_close(&b)&&selected==&b.devices->backing);
#else
 assert(prepare(&b,false)&&binds==2&&!takes);
#endif
 puts("block binding: explicit VM, retained restart, active rejection, init/close failure ownership and early handoff PASS");
}
