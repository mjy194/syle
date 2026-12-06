#include "async_exits.h"
extern "C" {
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/guest_wait.h"
}
enum vm_exit_action syle_async_exit(void *owner,void *ctx,struct firmware_vcpu_execution *cpu,
                                    const struct vm_exit_info *info,uint32_t expected,const struct syle_async_exit_ops *ops){
 if(ctx!=owner||!info||info->cpu_id||info->reason!=expected)return VM_EXIT_FAULT;
 switch(expected){
 case 7:
  if(ops->disk&&cpu->legacy_pic.active){
   if(!cpu->legacy_pic.window||!gw_window_exit(nullptr,ops->read,ops->write,
       cpu->legacy_pic.runtime.must_one,cpu->legacy_pic.runtime.allowed_one))return VM_EXIT_FAULT;
   cpu->legacy_pic.window=false;
   return VM_EXIT_CONTINUE;
  }
  if(!cpu->irq_window_rechecked)return VM_EXIT_FAULT;
  cpu->irq_window_rechecked=false;
  return VM_EXIT_CONTINUE;
 case 1:
  if(ops->persistent&&ops->peripheral_active()){
   ops->service_irq();
   return VM_EXIT_CONTINUE;
  }
  break;
 case 43:
  if(ops->tpr&&cpu->tpr.value&&cpu->tpr.threshold)return VM_EXIT_CONTINUE;
  break;
 case 37:
  if(ops->monitor)return VM_EXIT_CONTINUE;
  break;
 }
 return VM_EXIT_FAULT;
}
enum lvs_result syle_firmware_enter_cpu(struct firmware_vcpu_execution *cpu, struct syle_vm_handle handle,
 unsigned id,unsigned owner,struct lvs_state *bank,const struct lvs_ops *ops,
 enum lvs_result (*execute)(void *,struct lvs_state *,const struct lvs_ops *),void *context){
 if(!cpu||bank!=&cpu->state)return LVS_BAD_STATE;
 cpu->exit={};
 cpu->irq_window_rechecked=false;
 const auto result=syle_vm_ctx_enter_cpu(handle,id,owner,bank,ops,execute,context);
 if(result.status==LVS_EXIT)cpu->exit=result.exit;
 return result.status;
}
