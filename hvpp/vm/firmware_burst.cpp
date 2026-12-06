#include "firmware_burst.h"
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "exit_dispatch.h"
}
bool syle_nested_burst_eligible(enum lvs_result result,uint32_t entry,uint64_t consumed,uint64_t budget,uint64_t *reason,
                                bool (*read)(uint32_t,uint64_t *),bool (*accept)(uint64_t)){
 if(consumed>=budget||result!=LVS_EXIT||entry!=1||!read(0x4402,reason))return false;
 if(accept)return accept(*reason);
 uint64_t info,flags;
 return (*reason==23||*reason==25)&&read(0x440e,&info)&&(info&(1u<<10))&&read(0x6820,&flags)&&!(flags&0x200);
}
bool syle_nested_burst_enter(struct firmware_vcpu_execution *cpu,enum lvs_result *result,const struct syle_burst_entry_ops *ops){
 if(!ops->admit(cpu))return false;
 cpu->native.resume=1;cpu->native.entry_status=UINT32_MAX;
 *result=ops->enter(&cpu->state,&cpu->state_ops);
 if(!ops->safe())ops->fatal();
 return true;
}
bool syle_clock_burst_enter(struct firmware_vm *vm,uint64_t page,const struct syle_burst_entry_ops *ops){
 enum lvs_result result;
 if(!syle_nested_burst_enter(&vm->bsp,&result,ops))return false;
 if(ops->sync_paging&&result==LVS_EXIT&&vm->bsp.native.entry_status==1&&vm->bsp.native_paging&&
    !ops->sync_paging(&vm->bsp.mode))return false;
 struct vm_exit_receipt receipt;
 if(result!=LVS_EXIT||vm->bsp.native.entry_status!=1||!vm_exit_receipt_read(&vm->bsp.exit,0,page,&receipt))return false;
 vm->smp.cycle_exit_reason=receipt.reason;
 if(ops->readback)ops->readback();
 return true;
}
bool syle_clock_burst_build(struct firmware_vm *vm,struct syle_vm_handle *handle,struct vm_burst_ops *ops,uint64_t **observed,
                             uint64_t *counter,const struct vm_burst_ops *binding){
 if(!vm->smp.cycle_exit_pending||!vm->smp.cycle_clock_burst)return false;
 *handle=vm->vm_handle;
 *ops=*binding;
 *observed=counter;
 return true;
}
