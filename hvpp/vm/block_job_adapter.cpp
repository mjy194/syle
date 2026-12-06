#include "persistent_runtime.hpp"
extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
}

void syle_persistent_job(struct firmware_vm *vm,const struct firmware_block_work_ops *ops){
 auto *dev=vm->devices;
 firmware_block_work_run(&dev->state->block_work,static_cast<struct vrwt *>(static_cast<void *>(dev->disk)),
                         &dev->backing.store,ops);
}

namespace {
auto *writable(firmware_vm_devices &devices) {
 return reinterpret_cast<vrwt *>(devices.disk);
}
}

bool syle_persistent_busy(const firmware_vm *vm){
 const auto &dev=*vm->devices;
 return syle::vm_runtime::persistent_busy(dev.backing,dev.state?&dev.state->block_work:nullptr,
                                          writable(*vm->devices));
}
bool syle_persistent_service(firmware_vm *vm,void (*job)(void *)){
 auto &dev=*vm->devices;
 return syle::vm_runtime::persistent_service(dev.backing,dev.state?&dev.state->block_work:nullptr,
                                             writable(dev),job,vm);
}
bool syle_persistent_drain(firmware_vm *vm,void (*job)(void *)){
 auto &dev=*vm->devices;
 return syle::vm_runtime::persistent_drain(dev.backing,dev.state?&dev.state->block_work:nullptr,
                                           writable(dev),job,vm);
}
