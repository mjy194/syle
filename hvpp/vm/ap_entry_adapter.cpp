#include "entry_adapters.h"
extern "C" {
#include "../../hv/core/firmware_vcpu.h"
}
bool syle_ap_msr_gp(struct firmware_vcpu_execution *cpu, bool handoff, const struct syle_ap_event_ops *ops){
 struct vcpu_gp_event *event_state=&cpu->gp;
 uint64_t event,flags;
 if(event_state->busy){event_state->failed=true;return false;}
 if(event_state->failed||event_state->pending||!handoff||!cpu->mode.ia32e||
    !ops->read(nullptr,0x4016,&event)||event||!ops->read(nullptr,0x6820,&flags))return false;
 return vcpu_gp_stage(event_state,flags,0,ops->write);
}
