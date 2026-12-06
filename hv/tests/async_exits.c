#include "../../hvpp/vm/async_exits.h"
#include "../core/firmware_vcpu.h"
#include "../../hvpp/vm/runtime_abi.h"
#include "../guest_wait.h"
#include <assert.h>
#include <stdio.h>
#define SYLE_FIRMWARE_DISK
static struct {struct firmware_vcpu_execution bsp;struct syle_vm_handle vm_handle;} firmware_vm;
static unsigned reads,writes,services,entries,failed_read;
static bool write_ok=true;
static bool disk_read_field(void *ctx,uint32_t field,uint64_t *out){
 assert(!ctx);if(++reads==failed_read)return false;
 switch(field){case 0x4402:*out=7;break;case 0x4002:*out=0x80000004;break;case 0x6820:*out=0x202;break;default:*out=0;}
 return true;
}
static bool irq_write(void *ctx,uint32_t field,uint64_t value){assert(!ctx&&field==0x4002&&value==0x80000000);writes++;return write_ok;}
#ifdef SYLE_FIRMWARE_PERSISTENT
static bool peripheral_active;
static bool pci_pt_active(void){return peripheral_active;}
static void firmware_service_external_irq(void){services++;}
#endif
struct vm_cpu_result syle_vm_ctx_enter_cpu(struct syle_vm_handle handle,uint32_t id,uint32_t owner,
 struct lvs_state *bank,const struct lvs_ops *ops,enum lvs_result (*execute)(void *,struct lvs_state *,const struct lvs_ops *),void *ctx){
 (void)handle;(void)ops;(void)execute;(void)ctx;
 assert(!id&&!owner&&bank==&firmware_vm.bsp.state&&!firmware_vm.bsp.irq_window_rechecked&&!firmware_vm.bsp.exit.valid);
 entries++;return (struct vm_cpu_result){.status=LVS_BAD_STATE};
}
static enum vm_exit_action firmware_async_dispatch(void *ctx,const struct vm_exit_info *info,uint32_t reason){
 const struct syle_async_exit_ops ops={
#ifdef SYLE_FIRMWARE_DISK
  .disk=true,.read=disk_read_field,.write=irq_write,
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
  .persistent=true,.peripheral_active=pci_pt_active,.service_irq=firmware_service_external_irq,
#endif
#ifdef SYLE_WINDOWS_GUEST
  .tpr=true,
#ifdef SYLE_TRACE_E1_CR8
  .monitor=true,
#endif
#endif
 };
 return syle_async_exit(&firmware_vm,ctx,&firmware_vm.bsp,info,reason,&ops);
}
static enum vm_exit_action firmware_irq_window_cb(void *ctx,const struct vm_exit_info *info){return firmware_async_dispatch(ctx,info,7);}
static enum vm_exit_action firmware_external_irq_cb(void *ctx,const struct vm_exit_info *info){return firmware_async_dispatch(ctx,info,1);}
static enum vm_exit_action firmware_tpr_threshold_cb(void *ctx,const struct vm_exit_info *info){return firmware_async_dispatch(ctx,info,43);}
static enum vm_exit_action firmware_monitor_trap_cb(void *ctx,const struct vm_exit_info *info){return firmware_async_dispatch(ctx,info,37);}
static enum lvs_result firmware_run_cpu(unsigned id,unsigned owner,struct lvs_state *bank,
 const struct lvs_ops *ops,enum lvs_result (*execute)(void *,struct lvs_state *,const struct lvs_ops *),void *context){
 struct firmware_vcpu_execution *cpu=0;
 if(!id)cpu=&firmware_vm.bsp;
#ifdef SYLE_GUEST_SMP
 else if(id<FW_CPU_COUNT)cpu=&firmware_vm.aps[id-1].execution;
#endif
 return syle_firmware_enter_cpu(cpu,firmware_vm.vm_handle,id,owner,bank,ops,execute,context);
}


int main(void){
 struct vm_exit_info info={.reason=7};
 assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&!reads&&!writes);
 firmware_vm.bsp.irq_window_rechecked=true;
 assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE&&!firmware_vm.bsp.irq_window_rechecked);
 assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT);
 firmware_vm.bsp.legacy_pic.active=firmware_vm.bsp.legacy_pic.window=true;
 firmware_vm.bsp.legacy_pic.runtime.allowed_one=4;
 for(unsigned i=1;i<=6;i++){
  reads=0;failed_read=i;
  assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&firmware_vm.bsp.legacy_pic.window&&!writes);
 }
 failed_read=0;write_ok=false;
 assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&firmware_vm.bsp.legacy_pic.window&&writes==1);
 write_ok=true;assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE&&!firmware_vm.bsp.legacy_pic.window&&writes==2);
 assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&writes==2);
 firmware_vm.bsp.irq_window_rechecked=true;firmware_vm.bsp.exit.valid=1;
 assert(firmware_run_cpu(0,0,&firmware_vm.bsp.state,0,0,0)==LVS_BAD_STATE&&entries==1);
 assert(!firmware_vm.bsp.irq_window_rechecked);
 info.cpu_id=1;assert(firmware_irq_window_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&writes==2);info.cpu_id=0;
 info.reason=1;assert(firmware_external_irq_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&!services);
#ifdef SYLE_FIRMWARE_PERSISTENT
 peripheral_active=true;assert(firmware_external_irq_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE&&services==1);
 info.cpu_id=1;assert(firmware_external_irq_cb(&firmware_vm,&info)==VM_EXIT_FAULT&&services==1);info.cpu_id=0;
#endif
 info.reason=43;assert(firmware_tpr_threshold_cb(&firmware_vm,&info)==VM_EXIT_FAULT);
#ifdef SYLE_WINDOWS_GUEST
 uint8_t zero=0;firmware_vm.bsp.tpr.value=&zero;
 assert(firmware_tpr_threshold_cb(&firmware_vm,&info)==VM_EXIT_FAULT);
 firmware_vm.bsp.tpr.threshold=1;assert(firmware_tpr_threshold_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE);
#endif
 info.reason=37;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_TRACE_E1_CR8)
 assert(firmware_monitor_trap_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE);
#else
 assert(firmware_monitor_trap_cb(&firmware_vm,&info)==VM_EXIT_FAULT);
#endif
 assert(firmware_monitor_trap_cb(0,&info)==VM_EXIT_FAULT);
 puts("async exits: window proof consumption, real control restoration failures, entry reset and profile gates PASS");
}
