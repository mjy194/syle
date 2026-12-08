#include "firmware_dispatch.h"
#if !defined(SYLE_TEST_VM_MOCK_CTX)
#include "vm.hpp"
#else
extern "C" bool syle_vm_ctx_bind_exits(struct syle_vm_handle, const struct vm_exit_handlers *);
#endif
#include "vm_cpu_legacy.h"
#include "../hv/cpu_exit.h"
bool syle_firmware_exit_admit(uint64_t reason,struct firmware_exit_frame *out,bool *handled,const struct syle_exit_admission *o){
 *handled=false;
 uint64_t rip,len,q,vector,cs,user_ar=0;
 if(!o->read(0x681e,&rip)||!o->read(0x440c,&len)||!o->read(0x6400,&q)||!o->read(0x4408,&vector))return false;
 if(o->irq_ready&&!(vector&0x80000000)){
  if(vector){o->trace_text("OVMF.IRQ vectoring_invalid_payload=");o->trace_hex(vector);o->trace_text(" ignored_per_valid_bit\n");}
  vector=0; // Logical input only; the raw receipt is unchanged.
 }
 if(vector){o->trace_text("OVMF.CLOCK_APIC reject=vectoring value=");o->trace_hex(vector);o->trace_text("\n");return false;}
 if(reason==0&&o->debug_pf){*handled=true;return o->debug_pf(q);}
 if(!o->read(0x0802,&cs))return false;
 if(cs&3){
  if(!o->disk){o->trace_text("OVMF.CLOCK_APIC reject=cpl cs=");o->trace_hex(cs);o->trace_text("\n");return false;}
  bool allowed=reason==10||reason==16||reason==52;
  if(o->windows&&(reason==15||(reason==40&&o->win_irq())))allowed=true;
  uint64_t ar;
  if(!allowed||!o->raw_read(0x4816,&ar)||!o->user_identity(cs,ar))return false;
  if(o->windows){
   user_ar=ar;
   if(o->user32(cs,ar)&&(rip>UINT32_MAX||(reason!=52&&len>UINT64_C(0x100000000)-rip)))return false;
  }
 }
 uint64_t flags,blocking,pending_debug;
 if(!o->read(0x6820,&flags)||!o->read(0x4824,&blocking)||!o->read(0x6822,&pending_debug))return false;
 if(reason==48||reason==52){o->trace_text("OVMF.CLOCK_APIC instruction_gate reason=");o->trace_hex(reason);o->trace_text(" flags=");o->trace_hex(flags);o->trace_text(" blocking=");o->trace_hex(blocking);o->trace_text(" pending_debug=");o->trace_hex(pending_debug);o->trace_text(" cs=");o->trace_hex(cs);o->trace_text("\n");}
 // Keep actual VMCS blocking unchanged for asynchronous resume.
 if(o->windows&&(blocking==8||(reason==52&&!(blocking&~UINT64_C(0xb)))))blocking=0;
 *out={rip,len,q,vector,cs,flags,blocking,pending_debug,user_ar,reason};
 return true;
}
bool syle_firmware_timer(const struct firmware_exit_frame *f,bool (*read)(uint32_t,uint64_t *),
   bool (*resume)(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t),
   void (*log)(const char *),void (*hex)(uint64_t)){
 uint64_t dr7,event;
 if(!read(0x681a,&dr7)||!read(0x4016,&event))return false;
 const bool ok=resume(52,f->cs,f->flags,f->blocking,f->pending_debug,dr7,event,f->vector);
 log("OVMF.CLOCK_APIC preemption_resume_unchanged=");hex(ok);log(" dr7=");hex(dr7);log(" entry_event=");hex(event);log("\n");
 return ok;
}
bool syle_firmware_instruction_admit(uint64_t reason,const struct firmware_exit_frame *f,void (*log)(const char *)){
 if(!syle_bsp_instruction_state(reason,f)){log("OVMF.CLOCK_APIC reject=instruction_state\n");return false;}
 return true;
}
enum vm_exit_action syle_firmware_registered(void *owner,void *ctx,const struct vm_exit_info *info,uint32_t expected,
 syle_bsp_exit_fn handler,syle_ap_exit_fn ap,enum vm_exit_action (*route_ap)(void *,const struct vm_exit_info *,syle_ap_exit_fn),
 bool (*admit)(uint64_t,struct firmware_exit_frame *,bool *)){
 if(ctx!=owner||!info||info->reason!=expected)return VM_EXIT_FAULT;
 if(info->cpu_id)return route_ap?route_ap(ctx,info,ap):VM_EXIT_FAULT;
 struct firmware_exit_frame frame;bool handled;
 if(!admit(expected,&frame,&handled))return VM_EXIT_FAULT;
 return handled||handler(&frame)?VM_EXIT_CONTINUE:VM_EXIT_FAULT;
}
void syle_firmware_exit_table(struct vm_exit_handlers *out,void *context,const struct vm_exit_handlers *binding){
 *out=*binding;
 out->ctx=context;
 out->on_fallback=nullptr;
}
bool syle_firmware_dispatch_receipt(struct vm_exit_info *info,unsigned cpu,uint64_t reason){
 if(!(info->valid&CPU_EXIT_BASIC)||info->cpu_id!=cpu||info->reason!=reason)return false;
 info->owner_cpu=0;
 return true;
}
void syle_firmware_ap_begin(uint64_t *entries,uint32_t *resume){
 ++*entries;
 *resume=1;
}
bool syle_firmware_ap_timer(unsigned shift,bool (*write)(uint32_t,uint64_t)){
 return shift<=28&&write(0x482e,UINT64_C(1)<<(28-shift));
}
enum vm_exit_action syle_firmware_ap_registered(void *owner,void *ctx,const struct vm_exit_info *info,unsigned count,
 unsigned selected,uint64_t reason,syle_ap_exit_fn handler,bool (*failed)(const char *,bool)){
 if(ctx!=owner||!info||!info->cpu_id||info->cpu_id>=count||info->cpu_id!=selected||info->reason!=reason)return VM_EXIT_FAULT;
 const char *step="dispatch.exit_handler";
 if(handler&&handler(&step))return VM_EXIT_CONTINUE;
 (void)failed(step,true);
 return VM_EXIT_FAULT;
}


#ifdef SYLE_UEFI_BSP_PROVIDER
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../mach/umach_runtime.h"

uint64_t syle_bsp_dispatch_trace_begin(uint64_t reason);
void syle_bsp_dispatch_trace_finish(uint64_t reason, uint64_t start, bool ok);
bool syle_bsp_native_exit_admit(uint64_t, firmware_exit_frame *, bool *);
bool syle_bsp_native_timer_exit(const firmware_exit_frame *);
bool syle_bsp_native_instructions(struct firmware_vm *, const firmware_exit_frame *);
bool syle_bsp_native_io_exit(const firmware_exit_frame *);
bool syle_bsp_native_mmio_exit(const firmware_exit_frame *);
bool syle_bsp_native_cr_exit(const firmware_exit_frame *);
bool syle_bsp_native_rdmsr_exit(const firmware_exit_frame *);
bool syle_bsp_native_wrmsr_exit(const firmware_exit_frame *);
bool syle_bsp_native_wbinvd_exit(const firmware_exit_frame *);
vm_exit_action syle_bsp_native_async(void *, const vm_exit_info *, uint32_t);
vm_exit_action syle_ap_native_dispatch(void *, const vm_exit_info *);
}

namespace {
    bool syle_bsp_native_bsp_route(const firmware_exit_frame *frame) {
        return syle_bsp_native_instructions(&firmware_vm, frame);
    }

    vm_exit_action registered(void *ctx, const vm_exit_info *info, uint32_t expected, syle_bsp_exit_fn handler) {
        if (ctx != &firmware_vm || !info || info->reason != expected)
            return VM_EXIT_FAULT;
        if (info->cpu_id)
            return syle_ap_native_dispatch(ctx, info);
        firmware_exit_frame frame;
        bool handled;
        if (!syle_bsp_native_exit_admit(expected, &frame, &handled))
            return VM_EXIT_FAULT;
        return handled || handler(&frame) ? VM_EXIT_CONTINUE : VM_EXIT_FAULT;
    }

#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) \
    vm_exit_action deliver_##name(void *ctx, const vm_exit_info *info) { \
        return registered(ctx, info, reason, syle_bsp_native_##bsp); \
    }
#include "firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE

    vm_exit_action deliver_vmx(void *ctx, const vm_exit_info *info) {
        if (!info || !((info->reason >= 19 && info->reason <= 27) || info->reason == 50 || info->reason == 53))
            return VM_EXIT_FAULT;
        return registered(ctx, info, info->reason, syle_bsp_native_bsp_route);
    }

    template <uint32_t reason>
    vm_exit_action deliver_async(void *ctx, const vm_exit_info *info) {
        return syle_bsp_native_async(ctx, info, reason);
    }
}

extern "C" bool syle_firmware_bind_dispatch(struct firmware_vm *vm) {
    if (!vm || !vm->vm_handle.owner)
        return false;
    vm_exit_handlers handlers{};
    handlers.ctx = vm;
#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) handlers.on_##slot = deliver_##name;
#include "firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE
    handlers.on_vmx_instruction = deliver_vmx;
    handlers.on_irq_window = deliver_async<7>;
    handlers.on_external_irq = deliver_async<1>;
    handlers.on_tpr_threshold = deliver_async<43>;
    handlers.on_monitor_trap = deliver_async<37>;
#if !defined(SYLE_TEST_VM_MOCK_CTX)
    return vm->vm_handle.owner &&
           static_cast<syle::vm *>(vm->vm_handle.owner)->bind_exits_checked(vm->vm_handle.generation, handlers);
#else
    return syle_vm_ctx_bind_exits(vm->vm_handle, &handlers);
#endif
}
extern "C" bool syle_bsp_dispatch_receipt(struct firmware_vm *vm, uint64_t reason) {
    if (vm != &firmware_vm)
        return false;
    const uint64_t start = syle_bsp_dispatch_trace_begin(reason);
    auto receipt = vm->bsp.exit;
    if (!syle_firmware_dispatch_receipt(&receipt, 0, reason))
        return false;
    const bool ok = syle_vm_ctx_dispatch_cpu_exit(vm->vm_handle, &receipt) == VM_EXIT_CONTINUE;
    syle_bsp_dispatch_trace_finish(reason, start, ok);
    return ok;
}
#endif
