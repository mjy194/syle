#include "uefi_exits.h"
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
