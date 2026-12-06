#include "entry_adapters.h"
extern "C" {
#include "../../hv/core/firmware_vcpu.h"
#include "exit_dispatch.h"
}
bool syle_ap_msr_gp(struct firmware_vcpu_execution *cpu, bool handoff, const struct syle_ap_event_ops *ops){
 struct vcpu_gp_event *event_state=&cpu->gp;
 uint64_t event,flags;
 if(event_state->busy){event_state->failed=true;return false;}
 if(event_state->failed||event_state->pending||!handoff||!cpu->mode.ia32e||
    !ops->read(nullptr,0x4016,&event)||event||!ops->read(nullptr,0x6820,&flags))return false;
 return vcpu_gp_stage(event_state,flags,0,ops->write);
}
/* Called only after the AP's successful entry and host restoration are proven. */
bool syle_ap_gp_receipt(struct firmware_vcpu_execution *cpu, unsigned id, uint64_t page, const struct syle_ap_event_ops *ops){
 struct vm_exit_receipt receipt;
 if(!vm_exit_receipt_read(&cpu->exit,id,page,&receipt))return false;
 return vcpu_gp_complete(&cpu->gp,true,receipt.vectoring,receipt.interruption,0,ops->write);
}
bool syle_ap_prepare_event(struct firmware_vcpu_execution *cpu, unsigned id, bool handoff, unsigned *vector, const struct syle_ap_event_ops *ops){
 *vector=0;
 if(!firmware_vcpu_entry_events_valid(cpu))return ops->failure("prepare.event_owner",false);
 if(!vcpu_gp_entry(&cpu->gp,0,ops->read))return ops->failure("prepare.gp",false);
 if (ops->debug_control &&
     (!ops->debug_control(cpu) || !vcpu_debug_pf_entry(&cpu->debug_pf,nullptr,ops->read)))
  return ops->failure("prepare.debug_pf",false);
 if ((!ops->debug_control || !cpu->debug_pf.pending) && !cpu->gp.pending &&
     handoff && !ops->lapic_before(id,vector))
  return ops->failure("prepare.lapic_before",false);
 if (!firmware_vcpu_entry_events_valid(cpu))
  return ops->failure("prepare.event_owner",false);
 return true;
}
