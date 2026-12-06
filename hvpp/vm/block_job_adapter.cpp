#include "persistent_runtime.h"
extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
}

void syle_persistent_job(struct firmware_vm *vm,const struct firmware_block_work_ops *ops){
 auto *dev=vm->devices;
 firmware_block_work_run(&dev->state->block_work,static_cast<struct vrwt *>(static_cast<void *>(dev->disk)),
                         &dev->backing.store,ops);
}
