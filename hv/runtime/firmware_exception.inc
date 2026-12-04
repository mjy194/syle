/* Runtime exception adapters. The caller selects the stopped BSP VMCS of vm.
 * VMCS operations and debug-PF instrumentation remain runtime services. */
#include "firmware_gp_policy.h"
static bool firmware_exception_read(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
static bool firmware_exception_pending(const struct firmware_vm *vm){
#ifdef SYLE_DEBUG_L1_PF
 if(vm->bsp.debug_pf.pending)return true;
#endif
 return vm->bsp.gp.pending;
}
#ifdef SYLE_WINDOWS_GUEST
static uint64_t firmware_exception_info(const struct firmware_vm *vm){
 (void)vm;
#ifdef SYLE_DEBUG_L1_PF
 if(vm->bsp.debug_pf.pending)return 0x80000b0e;
#endif
 return 0x80000b0d;
}
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)
/* The caller admits the fault and selects this vCPU's stopped VMCS.
 * Fault injection keeps RIP; the guest IDT is consumed on VM-entry. */
static bool firmware_inject_gp(struct firmware_vcpu_execution *vcpu,uint64_t flags){
 uint64_t event;
 if(vcpu->gp.busy){vcpu->gp.failed=true;return false;}
 if(vcpu->gp.failed||vcpu->gp.pending||vcpu->legacy_pic.runtime.inflight||vcpu->irq_window.armed||
    vcpu->legacy_pic.window||!rd(0x4016,&event)||event)return false;
 return vcpu_gp_stage(&vcpu->gp,flags,0,pic_write);
}
#endif
#ifndef SYLE_WINDOWS_GUEST
static bool firmware_inject_strict_gp(struct firmware_vm *vm,uint64_t rip,unsigned len){
 struct fbg_exit e={.rip=rip};struct fmm_memory m={.memory=&vm->memory};uint64_t ar,cs,v;
 const uint32_t zero[]={0x4016,0x4018,0x401a,0x4824,0x4826,0x6822};
 if(len!=2||(uint32_t)vm->bsp.native.gpr[2]!=0xce||!irq_identity()||!vm->bsp.legacy_pic.active||
 vm->bsp.legacy_pic.runtime.inflight||vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE||vm->devices.state->legacy.master.reserved.serial||
 vm->bsp.irq_window.armed||vm->bsp.legacy_pic.window||vm->bsp.halt.halted)return false;
 for(unsigned i=0;i<sizeof zero/sizeof*zero;i++)if(!rd(zero[i],&v)||v)return false;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||ar>UINT32_MAX||!rd(0x0802,&cs)||cs>UINT16_MAX||
 !rd(0x681c,&e.rsp)||!rd(0x6818,&e.idtr)||!rd(0x4812,&e.idt_limit)||!rd(0x6816,&e.gdtr)||!rd(0x4810,&e.gdt_limit)||!rd(0x6820,&e.flags))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)cs;
 bool ok=fbg_inject(&vm->bsp.gp,&vm->bsp.gp_history,&m,&e,0,irq_write);
 log_text("OVMF.DISK unsupported_MSR_CE_GP injected=");log_hex(ok);log_text(" count=");log_hex(vm->bsp.gp_history.count);log_text("\n");return ok;
}
#endif
static bool firmware_exception_entry(struct firmware_vm *vm){
 uint64_t v;
 #ifdef SYLE_DEBUG_L1_PF
 if(!vcpu_debug_pf_entry(&vm->bsp.debug_pf,0,firmware_exception_read))return false;
 if(vm->bsp.debug_pf.pending)return !vm->bsp.gp.pending&&!vm->bsp.gp.failed&&!vm->bsp.gp.busy;
#endif
 if(vm->bsp.gp.failed||vm->bsp.gp.busy)return false;
 if(!vm->bsp.gp.pending)return true;
 if(!irq_identity()||vm->bsp.legacy_pic.runtime.inflight||vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE||vm->devices.state->legacy.master.reserved.serial||vm->bsp.legacy_pic.window||vm->bsp.irq_window.armed||
 !vcpu_gp_entry(&vm->bsp.gp,0,firmware_exception_read)||!rd(0x4826,&v)||v||!rd(0x4824,&v)||v)return false;
 return true;
}
static bool firmware_exception_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
#ifdef SYLE_WINDOWS_GUEST
 (void)reason;
#ifdef SYLE_DEBUG_L1_PF
 if(vm->bsp.debug_pf.pending){
  return vcpu_debug_pf_complete(&vm->bsp.debug_pf,proven,vector,0,pic_write);
 }
#endif
 return vcpu_gp_complete(&vm->bsp.gp,proven,vector,interruption,0,pic_write);
#else
 return proven&&irq_identity()&&fbg_after(&vm->bsp.gp,reason,vector,interruption,0,irq_write);
#endif
}
