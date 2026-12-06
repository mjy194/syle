#include "uefi_exits.h"
#include "bus_legacy.h"
#include "devices/state.h"
#include "../support/diag.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
#include "../../hv/core/firmware_smp.h"
#include "../../hv/firmware_fwcfg_transaction.h"
}

#include "firmware_dispatch.h"
extern "C" {
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/firmware_layout.h"
#include "../../hv/firmware_irq_apic.h"
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/core/firmware_rom.h"
#include "../../hv/firmware_irq_lvt.h"
#include "devices/pic/masked.h"
}

bool syle_uefi_legacy_mmio(const struct fmm_memory *mem,const struct fat_exit *ex,uint32_t ecx,uint32_t edx,
                            const struct syle_uefi_legacy_mmio *o){
 const auto &m=*mem;
 const auto &e=*ex;
 const uint64_t rip=e.rip,ar=m.cs_ar;
  if(!o->clock_sync())return false;
  if(o->cpu->irq_session.ready){o->trace("OVMF.IRQ live_owner last=");o->number(o->cpu->irq_session.owner.last);o->trace(" deadline=");o->number(o->cpu->irq_session.owner.deadline_bus);o->trace(" following_legacy_fields_are_retired_snapshot\n");}
  o->trace("OVMF.CLOCK_APIC before_mmio svr=");o->number(o->cpu->firmware_apic.device.apic.irq.svr);
  o->trace(" reference=");o->number(o->cpu->firmware_apic.reference);o->trace(" origin=");o->number(o->cpu->firmware_apic.clock.timer.origin);
  o->trace(" timer_last=");o->number(o->cpu->firmware_apic.clock.timer.last);o->trace(" deadline_bus=");o->number(o->cpu->firmware_apic.clock.timer.deadline_bus);
  o->trace(" period_bus=");o->number(o->cpu->firmware_apic.clock.timer.period_bus);o->trace(" divisor=");o->number(o->cpu->firmware_apic.clock.timer.divisor);o->trace("\n");
  o->trace("OVMF.CLOCK_APIC lint0_quiet_profile=");o->number(o->cpu->firmware_apic.device.lint0_extint_deasserted);
  o->trace(" lint1_nmi_quiet_profile=");o->number(o->cpu->firmware_apic.device.lint1_nmi_deasserted);
  o->trace(" pic_master=");o->number(o->pic->master);o->trace(" slave=");o->number(o->pic->slave);
  o->trace(" master_phase=");o->number(o->pic->chip[0].phase);o->trace(" slave_phase=");o->number(o->pic->chip[1].phase);o->trace("\n");
  if(o->code_region&&fwl_contains(o->code_region,e.physical,1)){
   o->instruction_diag(rip);
   enum fat_result result=fcode_mmio(&o->rom->code,o->cpu->native.gpr,&m,&e,true,0,o->pic_write);
   o->trace("OVMF.CODE_ROM result=");o->number((uint64_t)(int64_t)result);
   o->trace(" address=");o->number(o->rom->code.address);o->trace(" original=");o->number(o->rom->code.original);
   o->trace(" stage=");o->number(o->rom->code.stage);o->trace(" terminal=");o->number(o->rom->code.failed);
   o->trace(" immutable_backing_no_flash_write\n");
   if(result==FAT_FATAL)o->commit_failed();
   return result==FAT_COMMITTED;
  }
  /* Diagnostic stop only: do not complete/ignore the CODE write or change
   * EPT, guest page tables, flags, RIP, GPR, or any virtual device state. */
  if(e.physical==UINT64_C(0xffc84010)){
   struct fmm_code_diagnostic d;
   o->instruction_diag(rip);
   o->trace("OVMF.CODE_DIAG gla=");o->number(e.linear);o->trace(" gpa=");o->number(e.physical);
   o->trace(" rax=");o->number(o->cpu->native.gpr[0]);o->trace(" ds=");o->number(e.ds_base);
   o->trace(" flags=");o->number(e.rflags);o->trace(" vectoring=");o->number(e.vectoring);o->trace("\n");
   for(unsigned i=0;i<15;i++){o->trace("OVMF.CODE_DIAG gpr_index=");o->number(i);o->trace(" value=");o->number(o->cpu->native.gpr[i]);o->trace("\n");}
   if(fmm_diagnose_code_write(&m,e.linear,e.physical,&d)){
    o->trace("OVMF.CODE_DIAG mode=");o->number(d.walk.mode_ok);o->trace(" canonical=");o->number(d.walk.canonical);
    o->trace(" read_ok=");o->number(d.walk.read_ok);o->trace(" read_gpa=");o->number(d.walk.read_gpa);
    o->trace(" read_attrs=");o->number(d.walk.read_attributes);o->trace(" write_ok=");o->number(d.walk.write_ok);
    o->trace(" write_gpa=");o->number(d.walk.write_gpa);o->trace(" write_attrs=");o->number(d.walk.write_attributes);
    o->trace(" code_owner=");o->number(d.code_backing_ok);o->trace(" byte_ok=");o->number(d.byte_ok);
    o->trace(" original=");o->number(d.original);o->trace(" backing_stop=");o->number(d.walk.backing_stop);
    o->trace(" walk_stop=");o->number(d.walk.stop);o->trace("\n");
    for(unsigned i=0;i<d.walk.ept_count;i++){o->trace("OVMF.CODE_DIAG ept_level=");o->number(i);o->trace(" permissions=");o->number(d.walk.ept_permissions[i]);o->trace(" match=");o->number(d.walk.ept_matches[i]);o->trace("\n");}
    for(unsigned i=0;i<d.walk.count;i++){o->trace("OVMF.CODE_DIAG pt_level=");o->number(i);o->trace(" table_gpa=");o->number(d.walk.entries[i].table_gpa);o->trace(" entry_gpa=");o->number(d.walk.entries[i].entry_gpa);o->trace(" value=");o->number(d.walk.entries[i].value);o->trace("\n");}
   }
   o->trace("OVMF.CODE_DIAG stop_only_no_store_no_commit\n");
   return false;
  }
  if(o->vars_region&&fwl_contains(o->vars_region,e.physical,1)){
   o->instruction_diag(rip);
   struct fvr_trace rom_trace;
   enum fat_result rom_result=fvr_mmio_traced(&o->rom->vars,o->cpu->native.gpr,&m,&e,true,0,o->pic_write,&rom_trace);
   o->trace("OVMF.CACHE_KVM ROM_trace stage=");o->number(rom_trace.stage);
   o->trace(" available=");o->number(rom_trace.available);o->trace(" width=");o->number(rom_trace.width);
   o->trace(" write=");o->number(rom_trace.write);o->trace(" linear=");o->number(rom_trace.linear);
   o->trace(" value=");o->number(rom_trace.value);o->trace(" dr7=");o->number(e.dr7);
   o->trace(" entry_event=");o->number(e.entry_event);o->trace(" ds=");o->number(e.ds_base);
   o->trace(" es=");o->number(e.es_base);o->trace(" ss=");o->number(e.ss_base);o->trace("\n");
   if(rom_result==FAT_REJECTED){
    struct fmm_vars_diagnostic d;
    if(fmm_diagnose_vars_write(&m,e.linear,e.physical,&d)){
     o->trace("OVMF.CACHE_KVM ROM_walk mode=");o->number(d.mode_ok);o->trace(" canonical=");o->number(d.canonical);
     o->trace(" read_ok=");o->number(d.read_ok);o->trace(" read_gpa=");o->number(d.read_gpa);
     o->trace(" read_attrs=");o->number(d.read_attributes);o->trace(" write_ok=");o->number(d.write_ok);
     o->trace(" write_gpa=");o->number(d.write_gpa);o->trace(" write_attrs=");o->number(d.write_attributes);
     o->trace(" backing_ok=");o->number(d.vars_backing_ok);o->trace(" backing_stop=");o->number(d.backing_stop);
     o->trace(" stop=");o->number(d.stop);o->trace("\n");
     for(unsigned i=0;i<d.ept_count;i++){
      o->trace("OVMF.CACHE_KVM ROM_EPT level=");o->number(i);o->trace(" permission_bits=");o->number(d.ept_permissions[i]);
      o->trace(" expected_match=");o->number(d.ept_matches[i]);o->trace("\n");
     }
     for(unsigned i=0;i<d.count;i++){
      o->trace("OVMF.CACHE_KVM ROM_PTE level=");o->number(i);o->trace(" table_gpa=");o->number(d.entries[i].table_gpa);
      o->trace(" entry_gpa=");o->number(d.entries[i].entry_gpa);o->trace(" value=");o->number(d.entries[i].value);o->trace("\n");
     }
    }
   }
   if(rom_result==FAT_REJECTED){
    bool admission=o->dirty_admit();
    rom_result=fvdt_apply(&o->rom->vars_dirty,&o->rom->vars,o->cpu->native.gpr,&m,&e,
      admission,admission,0,o->sample,o->dirty_cas,o->pic_write);
    o->trace("OVMF.CACHE_KVM ROM_dirty admission=");o->number(admission);
    o->trace(" result=");o->number((uint64_t)(int64_t)rom_result);
    o->trace(" consumed=");o->number(o->rom->vars_dirty.transaction.consumed);
    o->trace(" CAS_confirmed=");o->number(o->rom->vars_dirty.transaction.dirty_changed);
    o->trace(" complete=");o->number(o->rom->vars_dirty.transaction.complete);
    o->trace(" terminal=");o->number(o->rom->vars_dirty.transaction.failed);
    o->trace(" failed_effect_not_rolled_back\n");
   }
   if(rom_result==FAT_FATAL){o->cpu->firmware_apic.failed=true;if(o->cpu->irq_session.ready){o->cpu->irq_session.failed=true;fti_quarantine(&o->cpu->irq_session.owner);}else o->cpu->firmware_apic.clock.timer.terminal=true;}
   o->trace("OVMF.CACHE_KVM vars_ROM_probe result=");o->number((uint64_t)(int64_t)rom_result);
   o->trace(" address=");o->number(o->rom->vars.address);o->trace(" original=");o->number(o->rom->vars.original);
   o->trace(" stage=");o->number(o->rom->vars.stage);o->trace(" terminal=");o->number(o->rom->vars.failed);
   o->trace(" immutable_backing_no_flash_write\n");
   return rom_result==FAT_COMMITTED;
  }
  if(e.physical==UINT64_C(0xfed40000)){
   o->instruction_diag(rip);
   uint64_t before_rax=o->cpu->native.gpr[0];
   enum fat_result tpm_result=ftt_mmio(&o->cpu->tpm_absent,o->cpu->native.gpr,&m,&e,true,0,o->pic_write);
   if(tpm_result==FAT_FATAL){o->cpu->firmware_apic.failed=true;if(o->cpu->irq_session.ready){o->cpu->irq_session.failed=true;fti_quarantine(&o->cpu->irq_session.owner);}else o->cpu->firmware_apic.clock.timer.terminal=true;}
   o->trace("OVMF.CACHE_KVM tpm_absent_byte result=");o->number((uint64_t)(int64_t)tpm_result);
   o->trace(" before_rax=");o->number(before_rax);o->trace(" after_rax=");o->number(o->cpu->native.gpr[0]);
   o->trace(" terminal=");o->number(o->cpu->tpm_absent.failed);o->trace(" no_TPM_security_claim\n");
   return tpm_result==FAT_COMMITTED;
  }
  if(o->cpu->irq_session.ready){
   bool halt_was_in_service=o->cpu->irq_session.owner.in_service;
   enum fat_result ir=fiap_mmio(&o->cpu->firmware_apic.device,&o->cpu->irq_session,o->cpu->native.gpr,&m,&e,0,o->pic_write);
   if(ir==FAT_REJECTED&&e.physical==UINT64_C(0xfee00320)){
    o->lvt_diag(&m,&e);
    bool admitted=o->irq_identity()&&o->observation_ok();
    ir=firmware_irq_lvt_write(true,&o->cpu->firmware_apic.device,&o->cpu->irq_session,o->cpu->native.gpr,&m,&e,admitted,0,o->irq_write);
    o->trace("OVMF.IRQ LVT_same_result=");o->number((uint64_t)(int64_t)ir);
    o->trace(" admitted=");o->number(admitted);o->trace(" last=");o->number(o->cpu->irq_session.owner.last);
    o->trace(" deadline=");o->number(o->cpu->irq_session.owner.deadline_bus);o->trace(" pending=");o->number(o->cpu->irq_session.owner.pending);
    o->trace(" ISR=");o->number(o->cpu->irq_session.owner.in_service);o->trace(" terminal=");o->number(o->cpu->irq_session.owner.terminal);o->trace("\n");
   }
   if(o->halt_observation&&ir==FAT_COMMITTED&&e.physical==UINT64_C(0xfee000b0)&&halt_was_in_service&&
      !o->cpu->irq_session.owner.in_service&&o->cpu->halt.wakeups>o->cpu->halt_last_eoi_wake){
    o->cpu->halt_last_eoi_wake=o->cpu->halt.wakeups;o->cpu->halt_eois++;
    o->trace("OVMF.HLT wake_EOI wakeups=");o->number(o->cpu->halt.wakeups);
    o->trace(" eois=");o->number(o->cpu->halt_eois);o->trace(" rip=");o->number(e.rip);o->trace(" committed_guest_EOI\n");
   }
   o->trace("OVMF.IRQ mmio result=");o->number((uint64_t)(int64_t)ir);
   o->trace(" gpa=");o->number(e.physical);o->trace(" pending=");o->number(o->cpu->irq_session.owner.pending);
   o->trace(" ISR=");o->number(o->cpu->irq_session.owner.in_service);o->trace("\n");
   return ir==FAT_COMMITTED;
  }
  struct fat_trace trace;
  enum fat_result result=fct_mmio_traced(&o->cpu->firmware_apic,o->cpu->native.gpr,&m,&e,ecx,edx,true,0,o->pic_write,&trace);
  o->trace("OVMF.CLOCK_APIC decode stage=");o->number(trace.stage);o->trace(" width=");o->number(trace.width);o->trace(" reg=");o->number(trace.reg);o->trace(" write=");o->number(trace.write);o->trace(" value=");o->number(trace.store_value);o->trace(" lvt=");o->number(trace.lvt);o->trace(" initial=");o->number(trace.initial);o->trace(" armed=");o->number(trace.armed);o->trace("\n");
  o->trace("OVMF.CLOCK_APIC mmio_result=");o->number((uint64_t)(int64_t)result);o->trace(" cs_ar=");o->number(ar);o->trace(" ept_caps=");o->number(o->caps);o->trace(" gla=");o->number(e.linear);o->trace("\n");
  if(result==FAT_REJECTED&&trace.stage==3&&e.physical>=UINT64_C(0xfee00000)&&
     e.physical<UINT64_C(0xfee01000)&&e.physical!=UINT64_C(0xfee00020)){
   o->trace("OVMF.CACHE_KVM APIC_other_rejection read_only_walk\n");
   o->id_diag(&m,&e); /* Generic owned walk; ID-tagged fields identify reuse. */
   if(e.physical==UINT64_C(0xfee000f0)){
    bool admission=o->dirty_admit();
    result=fsdt_apply(&o->cpu->apic_svr_dirty,&o->cpu->firmware_apic,o->cpu->native.gpr,&m,&e,ecx,edx,
       admission,admission,0,o->sample,o->dirty_cas,o->pic_write);
    o->trace("OVMF.CACHE_KVM APIC_SVR_dirty admission=");o->number(admission);
    o->trace(" result=");o->number((uint64_t)(int64_t)result);
    o->trace(" consumed=");o->number(o->cpu->apic_svr_dirty.consumed);
    o->trace(" CAS_confirmed=");o->number(o->cpu->apic_svr_dirty.dirty_known);
    o->trace(" complete=");o->number(o->cpu->apic_svr_dirty.complete);
    o->trace(" terminal=");o->number(o->cpu->apic_svr_dirty.failed);
    o->trace(" svr=");o->number(o->cpu->firmware_apic.device.apic.irq.svr);
    o->trace(" timer_last=");o->number(o->cpu->firmware_apic.clock.timer.last);
    o->trace(" deadline_bus=");o->number(o->cpu->firmware_apic.clock.timer.deadline_bus);
    o->trace(" timer_terminal=");o->number(o->cpu->firmware_apic.clock.timer.terminal);
    o->trace(" failed_effect_not_rolled_back\n");
   }
  }
  if(result==FAT_REJECTED&&trace.stage==3&&e.physical==UINT64_C(0xfee00020)){
   o->id_diag(&m,&e);
   bool admission=o->dirty_admit(); /* Same fixed EPT, VPID-off, exclusive-vCPU contract. */
   result=faat_apply(&o->cpu->apic_accessed,&o->cpu->firmware_apic,o->cpu->native.gpr,&m,&e,ecx,edx,
      admission,admission,0,o->sample,o->accessed_cas,o->pic_write);
   o->trace("OVMF.CACHE_KVM APIC_ID_accessed admission=");o->number(admission);
   o->trace(" result=");o->number((uint64_t)(int64_t)result);
   o->trace(" consumed=");o->number(o->cpu->apic_accessed.consumed);
   o->trace(" CAS_confirmed=");o->number(o->cpu->apic_accessed.accessed_known);
   o->trace(" complete=");o->number(o->cpu->apic_accessed.complete);
   o->trace(" terminal=");o->number(o->cpu->apic_accessed.failed);
   o->trace(" rax=");o->number(o->cpu->native.gpr[0]);
   o->trace(" failed_effect_not_rolled_back\n");
  }
  if(e.physical==UINT64_C(0xfee003e0)){
   o->trace("OVMF.CACHE_KVM virtual_divider_transition result=");o->number((uint64_t)(int64_t)result);
   o->trace(" dcr=");o->number(o->cpu->firmware_apic.clock.dcr);o->trace(" divisor=");o->number(o->cpu->firmware_apic.clock.timer.divisor);
   o->trace(" initial=");o->number(o->cpu->firmware_apic.clock.timer.initial);o->trace(" last=");o->number(o->cpu->firmware_apic.clock.timer.last);
   o->trace(" period_bus=");o->number(o->cpu->firmware_apic.clock.timer.period_bus);o->trace(" deadline_bus=");o->number(o->cpu->firmware_apic.clock.timer.deadline_bus);
   o->trace(" terminal=");o->number(o->cpu->firmware_apic.clock.timer.terminal);o->trace(" explicit_Syle_nondefault_contract\n");
  }
  return result==FAT_COMMITTED;

}
static bool fwcfg_ram_write(void*ctx,uint8_t*target,const uint8_t*bytes,unsigned count){
 (void)ctx;if(!target||!bytes||count>64)return false;
 for(unsigned i=0;i<count;i++)((volatile uint8_t*)target)[i]=bytes[i];
 return true;
}
bool syle_uefi_fwcfg(const syle_uefi_pio *o,const firmware_exit_frame *f){
 if(!o||!o->devices||!o->memory||!o->piix||!o->gpr)return false;
 const auto &p=*o->piix;
 const auto rip=f->rip;
 const auto length=static_cast<unsigned>(f->len);
 auto &d=o->devices->firmware_config;
 fmm_memory m{};m.memory=o->memory;
 fwc_exit e{};e.rip=rip;e.qualification=f->q;e.length=length;e.flags=f->flags;
 e.blocking=f->blocking;e.pending_debug=f->pending_debug;e.vectoring=f->vector;e.info_supported=o->fwcfg_info;
 uint64_t ar,selector,info,es_ar;
 if(!p.read(0x6800,&m.cr0)||!p.read(0x6802,&m.cr3)||!p.read(0x6804,&m.cr4)||!p.read(0x2806,&m.efer)||
 !p.read(0x6808,&m.cs_base)||!p.read(0x4816,&ar)||!p.read(0x0802,&selector)||
 !p.read(0x681a,&e.dr7)||!p.read(0x4016,&e.entry_event)||!p.read(0x6806,&e.es_base)||
 !p.read(0x4814,&es_ar)||!p.read(0x640a,&e.linear)||!p.read(0x440e,&info))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.info=(uint32_t)info;e.es_ar=(uint32_t)es_ar;
 if(!p.sync())return false;
 bool ok=fwc_apply(&d,o->gpr,&m,&e,true,0,fwcfg_ram_write,p.commit);
 p.trace("OVMF.CLOCK_APIC fwcfg ok=");p.number(ok);p.trace(" stage=");p.number(d.stage);p.trace(" info_supported=");p.number(e.info_supported);p.trace(" selector=");p.number(d.stream.selector);p.trace(" cursor=");p.number(d.stream.cursor);p.trace(" rcx=");p.number(o->gpr[2]);p.trace(" rdi=");p.number(o->gpr[5]);p.trace(" info=");p.number(info);p.trace(" es_ar=");p.number(es_ar);p.trace("\n");
 if(!ok)p.diagnose(rip);
 return ok;
}
bool syle_uefi_cmos(const syle_uefi_pio *o,uint64_t g[15],const firmware_exit_frame *f,bool bsp){
 if(!o||!o->devices||!o->bsp||!o->piix||!o->read||!o->write||!o->irq_identity)return false;
 auto &d=*o->devices;
 const auto &p=*o->piix;
 const uint64_t rip=f->rip,q=f->q,cs=f->cs,flags=f->flags,blocking=f->blocking,pending_debug=f->pending_debug,vector=f->vector;
 const unsigned len=static_cast<unsigned>(f->len),port=static_cast<unsigned>(q>>16);
   if(o->smp_state&&port==0x71&&d.rtc.rtc.index==15&&o->smp_state->handoff){
    uint8_t op[15];size_t count=p.fetch(rip,op);
    if((q&7)||!vmx_scalar_io_encoding(q,len,op,count)||(!(q&64)&&(uint16_t)g[3]!=port))return false;
    if(!o->write(0x681e,rip+len))return false;
    if(q&8)g[0]=(g[0]&~UINT64_C(255))|o->smp_state->shutdown_code;
    else o->smp_state->shutdown_code=(uint8_t)g[0];
    return true;
   }
   if(bsp&&!p.sync())return false;
   if(o->rtc_calendar&&q==UINT64_C(0x710000)&&
      (lrtc_calendar_register(d.rtc.rtc.index)||d.rtc.rtc.index==11)){
    uint8_t bytes[15];size_t count=p.fetch(rip,bytes);
    if(!vmx_scalar_io_encoding(q,len,bytes,count))return false;
    return fcr_io(&d.rtc,g,rip,(unsigned)(cs&3),30,q,(unsigned)len,
                  *p.epoch,*p.reference,0,p.commit);
   }
   const auto index=d.rtc.rtc.index;
   fcr_access_kind kind;
   const char *before,*after;
   if(q==UINT64_C(0x700008)){
    kind=FCR_READ_INDEX;before="OVMF.CMOS_INDEX actual_bytes available=";after="OVMF.CMOS_INDEX result=";
   }else if(q==UINT64_C(0x710008)&&(index==1||index==3||index==5)){
    kind=FCR_READ_ALARM;before="OVMF.CMOS_ALARM_READ actual_bytes available=";after="OVMF.CMOS_ALARM_READ result=";
   }else if(q==UINT64_C(0x710000)&&index!=15){
    kind=index==13?FCR_WRITE_VALID:FCR_WRITE_RATE;
    before="OVMF.CMOS_FIXED_WRITE actual_bytes available=";after="OVMF.CMOS_FIXED_WRITE result=";
   }else{
    return fcr_io(&d.rtc,g,rip,(unsigned)(cs&3),30,q,len,*p.epoch,*p.reference,0,p.commit);
   }
    fat_exit e{};e.rip=rip;e.qualification=q;e.reason=30;e.rflags=flags;
    e.blocking=blocking;e.pending_debug=pending_debug;e.vectoring=static_cast<uint32_t>(vector);
    uint64_t dr7,event;uint8_t bytes[15];size_t available=p.fetch(rip,bytes);
    p.trace(before);p.number(available);
    for(size_t i=0;i<available;i++){p.trace(" byte=");p.number(bytes[i]);}
    p.trace(" len=");p.number(len);p.trace(" actual_dx=");p.number(g[3]&0xffff);
    p.trace(" index=");p.number(d.rtc.rtc.index);p.trace(" private_nmi_mask=");p.number(d.rtc.rtc.nmi_mask);
    p.trace(" flags=");p.number(flags);p.trace(" blocking=");p.number(blocking);
    p.trace(" pending_debug=");p.number(pending_debug);p.trace(" before_rax=");p.number(g[0]);p.trace("\n");
    if(!o->bsp->irq_session.ready||(bsp&&!o->irq_identity())||!syle::diag::ok()||
       !o->read(0x681a,&dr7)||!o->read(0x4016,&event))return false;
    e.dr7=dr7;e.entry_event=(uint32_t)event;
    const auto result=fcr_access(kind,&d.rtc_access,&d.rtc,g,&e,len,(unsigned)(cs&3),bytes,available,true,0,p.commit);
    p.trace(after);p.number((uint64_t)(int64_t)result);
    p.trace(" after_rax=");p.number(g[0]);p.trace(" index=");p.number(d.rtc.rtc.index);
    p.trace(" private_nmi_mask=");p.number(d.rtc.rtc.nmi_mask);
    p.trace(" owner_pending=");p.number(o->bsp->irq_session.owner.pending);
    p.trace(" owner_ISR=");p.number(o->bsp->irq_session.owner.in_service);p.trace("\n");
    if(result==FAT_FATAL){o->bsp->irq_session.failed=true;fti_quarantine(&o->bsp->irq_session.owner);}
    return result==FAT_COMMITTED;
}
