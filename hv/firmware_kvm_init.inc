#include "../hvpp/hv/vmx/nested/nested_vmx.h"
#ifdef SYLE_NESTED_VMX_TIMER
#define NESTED_TIMER_SHIFT 4u /* L1 sees a 10 MHz TSC. */
#endif

/* Virtual control MSRs shared by the enabled L1 vCPUs. No MSR
 * number or VMX pointer supplied by L1 is used on the physical processor. */
static bool nested_capability(uint32_t msr,uint64_t *value){
 const uint32_t primary=(1u<<2)|(1u<<3)|(1u<<7)|(1u<<9)|(1u<<10)|(1u<<11)|
   (1u<<15)|(1u<<16)|(1u<<19)|(1u<<20)|(1u<<23)|(1u<<24)|(1u<<29)|(1u<<31);
#ifdef SYLE_M2_WINDOWS
 /* Our virtual legacy controls already permit zero for every control.
  * The true-control MSRs therefore have the same allowed settings. */
 if(msr>=0x48d&&msr<=0x490)msr=0x481+(msr-0x48d);
#endif
 switch(msr){
 case 0x480:*value=NVMX_REVISION|(UINT64_C(4096)<<32)|(UINT64_C(6)<<50);
#ifdef SYLE_M2_WINDOWS
  *value|=UINT64_C(1)<<55;
#endif
  break;
 case 0x481:
  *value=UINT64_C(9)<<32;
#ifdef SYLE_NESTED_VMX_TIMER
  *value|=UINT64_C(1)<<38;
#endif
  break;
 case 0x482:*value=(uint64_t)primary<<32;break;
 case 0x483:*value=UINT64_C(0x8204)<<32;
#ifdef SYLE_M2_WINDOWS
  if(firmware_vm.bsp.native.pmu_available)*value|=UINT64_C(1)<<44;
#endif
  break;
 case 0x484:*value=UINT64_C(0x204)<<32;
#ifdef SYLE_M2_WINDOWS
  if(firmware_vm.bsp.native.pmu_available)*value|=UINT64_C(1)<<45;
#endif
  break;
 case 0x491: /* VM functions */
 case 0x492: /* tertiary controls */
  *value=0;break;
 case 0x485:
#ifdef SYLE_NESTED_VMX_TIMER
  *value=NESTED_TIMER_SHIFT;
#else
  *value=0;
#endif
  break;
 case 0x486:*value=0x80000021;break;
 case 0x487:*value=0xe005003f;break;
 case 0x488:*value=0x2000;break;
 case 0x489:*value=0x26f8|FCM_PCE;
#ifdef SYLE_M2_WINDOWS
  *value|=firmware_vm.bsp.native.extra_cr4;
#endif
  break;
 case 0x48a:*value=0x2e;break;
 case 0x48b:
  *value=UINT64_C(2)<<32;
#ifdef SYLE_M2_WINDOWS
  *value|=UINT64_C(1)<<37; /* Virtual VPID, VMCS02 runs untagged. */
#endif
#ifdef SYLE_M2_DUAL_VCPU
  if(host_pool.bsp.host.caps.secondary&(UINT64_C(1)<<39))*value|=UINT64_C(1)<<39;
#endif
  break;
 case 0x48c:*value=(1u<<6)|(1u<<14)|(1u<<20)|(1u<<25)|(1u<<26);
#ifdef SYLE_M2_WINDOWS
  *value|=(1u<<16)|(1u<<17)|(UINT64_C(0xf01)<<32);
#endif
  break;
 default:return false;
 }
 return true;
}

#include "../hvpp/hv/vmx/nested/nested_operand.h"
#include "../hvpp/hv/vmx/nested/nested_local_invept.h"
#include "firmware_nested_entry.inc"


/* Opaque VMCS12 data after Intel's revision/abort header. A cleared
 * region can outlive the active slot. No host pointer or launch flag is
 * serialized. Linux also allocates fresh, zeroed regions for new vCPUs. */
#define CLEARED_VMCS12_TAG UINT64_C(0x53594c45434c5201)
_Static_assert(16+sizeof firmware_vm.nested_current->vmcs.fields<=4096,"cleared VMCS12 fits one page");
static bool nested_bind_region(uint64_t page,bool clear){
 uint64_t tag,fields[NVMX_FIELDS];
 if(!fwm_read_ram(&firmware_vm.memory,page+8,&tag,sizeof tag))return false;
 if(tag!=CLEARED_VMCS12_TAG)return clear&&nvmx_bind_cleared(&firmware_vm.nested_current->vmcs,page,NULL);
 return fwm_read_ram(&firmware_vm.memory,page+16,fields,sizeof fields)&&nvmx_bind_cleared(&firmware_vm.nested_current->vmcs,page,fields);
}
static bool nested_save_cleared(uint64_t page,const uint64_t fields[NVMX_FIELDS]){
 const uint64_t tag=CLEARED_VMCS12_TAG;
 return fwm_write_ram(&firmware_vm.memory,page+16,fields,sizeof firmware_vm.nested_current->vmcs.fields)&&
        fwm_write_ram(&firmware_vm.memory,page+8,&tag,sizeof tag);
}

static struct nvmx *nested_find_parked(struct nested_l1_context *ctx,uint64_t page){
 for(unsigned i=0;i<NESTED_PARKED_VMCS;i++){
  struct nvmx *vmcs=&ctx->parked_vmcs[i];
  if(vmcs->active&&vmcs->current==page)return vmcs;
 }
 return NULL;
}

/* Parked VMCSs retain their virtual launch state in L0-owned storage. */
static bool nested_load_next(struct nested_l1_context *ctx,struct nvmx *parked,
                             uint64_t page,uint32_t revision){
 if(revision!=NVMX_REVISION)return false;
 struct nvmx previous=ctx->vmcs;
 if(parked){
  ctx->vmcs=*parked;
 }else{
  for(unsigned i=0;i<NESTED_PARKED_VMCS;i++){
   if(!ctx->parked_vmcs[i].active){parked=&ctx->parked_vmcs[i];break;}
  }
  if(!parked)return false;
  ctx->vmcs=(struct nvmx){.root=true,.on_region=previous.on_region,.physical_bits=previous.physical_bits,
                       .vmcs_region=NVMX_NONE,.current=NVMX_NONE};
  if(!nested_bind_region(page,false)){ctx->vmcs=previous;return false;}
 }
 *parked=previous;
 nested_drop_cpu();
 nested_drop_ept();
 return true;
}

static bool nested_root_instruction(uint64_t reason,uint64_t rip,uint64_t len,
                                    uint64_t qualification,uint64_t flags){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 ctx->irq0_cost.vmx_ops++;
 uint8_t bytes[15];uint64_t regs[16];
 struct nested_operand op;
 if(!(ctx->l1_mode->cr4&0x2000)||!ctx->l1_mode->ia32e||!firmware_vm.bsp.legacy_pic.active)return false;
 /* Register VMREAD/VMWRITE exits already identify both operands in
  * hardware. Memory forms still need translation and an address check. */
 uint64_t info=0;
 if((reason==23||reason==25)&&!rd(0x440e,&info))return false;
 if((reason==23||reason==25)&&(info&(1u<<10))&&(len==3||len==4)){
  uint64_t cs,ar,base;
  if(!rd(0x0802,&cs)||(cs&7)||!rd(0x4816,&ar)||!disk_cs_identity(cs,ar)||
     !rd(0x6808,&base)||base||
     rip>UINT64_MAX-len||((rip+len)>>47!=0&&(rip+len)>>47!=0x1ffff))return false;
  op=(struct nested_operand){.op=reason==23?NVMX_READ:NVMX_WRITE,
     .regA=(info>>3)&15,.regB=(info>>28)&15};
  if(!vcpu_reg_read(ctx->l1_native->gpr,op.regB,&regs[op.regB])||!vcpu_reg_read(ctx->l1_native->gpr,op.regA,&regs[op.regA]))return false;
 }else{
  for(unsigned i=0;i<16;i++)if(!vcpu_reg_read(ctx->l1_native->gpr,i,&regs[i]))return false;
  if(!nested_decode_operand(bytes,io_instruction_fetch(rip,bytes),rip,regs,reason,&op)||
     op.length!=len)return false;
 }
 struct nvmx_request request={.op=op.op,.flags=flags};
 uint64_t gpa=0;
 struct nvmx_result result;
 if(op.memory){
  uint64_t info;
  struct fmm_memory m={.memory=&firmware_vm.memory,.cr0=ctx->l1_mode->cr0,.cr3=ctx->l1_mode->cr3,
    .cr4=ctx->l1_mode->cr4,.efer=ctx->l1_mode->efer};
  uint64_t ar,cs;
  if(!rd(0x4816,&ar)||!rd(0x0802,&cs)||!rd(0x6808,&m.cs_base))return false;
  m.cs_ar=ar;m.cs_selector=cs;
  if(!rd(0x440e,&info)||!nested_memory_exit_matches(info,qualification,regs,op.ea)||
     !fmm_translate(&m,op.ea,(op.op==NVMX_PTRST||op.op==NVMX_READ)?FMM_WRITE:FMM_READ,&gpa))return false;
  if(op.op==NVMX_INVVPID){
#ifdef SYLE_M2_WINDOWS
   uint64_t id,linear,second;
   if(op.ea>UINT64_MAX-15||
      !fmm_translate(&m,op.ea+15,FMM_READ,&second))return false;
   uint8_t descriptor[16];
   unsigned first=4096-(op.ea&4095);
   if(first>16)first=16;
   if(!fwm_read_ram(&firmware_vm.memory,gpa,descriptor,first)||
      (first<16&&!fwm_read_ram(&firmware_vm.memory,second-(15-first),descriptor+first,16-first)))return false;
   __builtin_memcpy(&id,descriptor,8);
   __builtin_memcpy(&linear,descriptor+8,8);
   uint64_t type=regs[op.regB];
   bool valid=type<=3 && !(id>>16) && (type==2||id) &&
              (type!=0||(linear>>47)==0||(linear>>47)==0x1ffff);
   /* VMCS02 has VPID disabled. Its exit already discarded all L2
    * linear translations, including global mappings, on this CPU. */
   result=nvmx_invept_result(&ctx->vmcs,valid,flags);
#else
   return false;
#endif
  }else if(op.op==NVMX_INVEPT){
   uint64_t descriptor[2];
   if(!fwm_read_ram(&firmware_vm.memory,gpa,descriptor,sizeof descriptor))return false;
   uint64_t type=regs[op.regB];
   enum nested_local_invept_status status=nested_local_invept_check_allcontexts(type,descriptor[0],descriptor[1],ctx->vmcs.physical_bits);
   if(status==NESTED_LOCAL_INVEPT_UNSUPPORTED)return false;
   result=nvmx_invept_result(&ctx->vmcs,status==NESTED_LOCAL_INVEPT_OK,flags);
  }else if(op.op!=NVMX_PTRST&&op.op!=NVMX_READ){
   if(!fwm_read_ram(&firmware_vm.memory,gpa,&request.operand,8))return false;
   if(!(request.operand&4095)&&fwm_ram_range(request.operand,4096)){
    /* A live region has one owner. A different CPU can bind the VMCS12
     * from guest RAM after the original CPU has issued VMCLEAR. */
    for(unsigned i=0;i<FW_CPU_COUNT;i++){
     const struct nvmx *other=&firmware_vm.nested[i].vmcs;
     if(other!=&ctx->vmcs&&other->root&&
        (request.operand==other->on_region||(other->active&&request.operand==other->current)||
         nested_find_parked(&firmware_vm.nested[i],request.operand)))return false;
    }
    if(!fwm_read_ram(&firmware_vm.memory,request.operand,&request.region_revision,4))return false;
    struct nvmx *parked=nested_find_parked(ctx,request.operand);
    /* KVM initializes another vCPU while a different VMCS remains
     * current. VMCLEAR on the inactive page leaves that current owner
     * and its VMCS02 intact. The cleared page is bound on its first load. */
    if(op.op==NVMX_CLEAR&&ctx->vmcs.root&&(ctx->vmcs.active||parked)&&
       request.operand!=ctx->vmcs.current&&request.operand!=ctx->vmcs.on_region){
     if(parked){
      if(!nested_save_cleared(request.operand,parked->fields))return false;
      *parked=(struct nvmx){0};
     }else{
      uint64_t tag;
      if(!fwm_read_ram(&firmware_vm.memory,request.operand+8,&tag,sizeof tag))return false;
      if(tag!=CLEARED_VMCS12_TAG){
       const uint64_t empty[NVMX_FIELDS]={0};
       if(!nested_save_cleared(request.operand,empty))return false;
      }
     }
     return wr(0x6820,flags&~UINT64_C(0x8d5))&&wr(0x681e,rip+len);
    }
    if(op.op==NVMX_PTRLD&&ctx->vmcs.root&&request.operand!=ctx->vmcs.current&&
       request.operand!=ctx->vmcs.on_region&&(ctx->vmcs.active||parked)){
     if(!nested_load_next(ctx,parked,request.operand,request.region_revision))return false;
    }
    if(op.op==NVMX_ON&&!ctx->vmcs.root)ctx->vmcs.on_region=request.operand;
    if((op.op==NVMX_CLEAR||op.op==NVMX_PTRLD)&&ctx->vmcs.root&&!ctx->vmcs.active&&
       request.operand!=ctx->vmcs.on_region&&
       !nested_bind_region(request.operand,op.op==NVMX_CLEAR))return false;
   }else if(op.op!=NVMX_ON)return false;
  }
 }
 if(op.op==NVMX_WRITE||op.op==NVMX_READ){
  request.field=regs[op.regB];
  if(op.op==NVMX_WRITE)request.value=regs[op.regA];
  ctx->last_field=request.field;
#ifdef SYLE_M2_WINDOWS
  if(!firmware_vm.bsp.native.pmu_available&&((request.field&~UINT64_C(1))==0x2808||
                             (request.field&~UINT64_C(1))==0x2c04))request.field=UINT64_MAX;
#endif
 }
 if(op.op==NVMX_OFF)
  for(unsigned i=0;i<NESTED_PARKED_VMCS;i++)if(ctx->parked_vmcs[i].active)return false;
 if(op.op!=NVMX_INVEPT&&op.op!=NVMX_INVVPID)result=nvmx_execute(&ctx->vmcs,request);
#ifdef SYLE_M2_WINDOWS
 if(result.status==NVMX_ENTRY_REQUEST){
  uint64_t entry,exit,guest,host_ctrl,host_cr4,required_cr4,allowed_cr4;
  if(!nvmx_peek(&ctx->vmcs,0x6c04,&host_cr4)||
     !nested_capability(0x488,&required_cr4)||!nested_capability(0x489,&allowed_cr4))return false;
  if(!nvmx_peek(&ctx->vmcs,0x4012,&entry)||!nvmx_peek(&ctx->vmcs,0x400c,&exit)||
     !nvmx_peek(&ctx->vmcs,0x2808,&guest)||!nvmx_peek(&ctx->vmcs,0x2c04,&host_ctrl))return false;
  uint64_t secondary,vpid;
  if(!nvmx_peek(&ctx->vmcs,0x401e,&secondary)||!nvmx_peek(&ctx->vmcs,0,&vpid))return false;
  if((secondary&32)&&!vpid)result=nvmx_entry_fail(&ctx->vmcs,7,flags);
  else if(((entry&(1u<<13))||(exit&(1u<<12)))&&!firmware_vm.bsp.native.pmu_available)
   result=nvmx_entry_fail(&ctx->vmcs,7,flags);
  else if((host_cr4&required_cr4)!=required_cr4||(host_cr4&~allowed_cr4)||
          ((exit&(1u<<12))&&!gpm_valid_global(host_ctrl)))
   result=nvmx_entry_fail(&ctx->vmcs,8,flags);
  else if((entry&(1u<<13))&&!gpm_valid_global(guest))
   return nvmx_failed_entry_finish(&ctx->vmcs,0x80000021,0)&&nested_reflect_host();
 }
#endif
 if(result.status==NVMX_ENTRY_REQUEST)return nested_run_entry();
 if(result.status!=NVMX_SUCCESS&&result.status!=NVMX_FAIL_VALID&&
    result.status!=NVMX_FAIL_INVALID)return false;
 if(result.status==NVMX_SUCCESS){
  if(op.op==NVMX_CLEAR&&!nested_save_cleared(request.operand,ctx->vmcs.fields))return false;
  if(op.op==NVMX_OFF||op.op==NVMX_CLEAR)nested_drop_cpu();
  if(op.op==NVMX_INVEPT||op.op==NVMX_OFF||op.op==NVMX_CLEAR)nested_drop_ept();
  if(op.op==NVMX_PTRST&&!fwm_write_ram(&firmware_vm.memory,gpa,&result.value,8))return false;
  if(op.op==NVMX_READ){
   if(op.memory){if(!fwm_write_ram(&firmware_vm.memory,gpa,&result.value,8))return false;}
   else if(!vcpu_reg_write(ctx->l1_native->gpr,op.regA,result.value))return false;
  }
 }
 return wr(0x6820,result.flags)&&wr(0x681e,rip+len);
}

static bool nested_msr_supported(uint32_t id){
 return id==0x1d9||id==0x277||(id>=0x480&&id<=0x492);
}
static bool nested_read_msr(uint64_t g[15],uint64_t rip,unsigned len){
 uint32_t id=g[2];uint64_t value;
 if(len!=2)return false;
 if(id==0x1d9){if(!rd(0x2802,&value)||value)return false;}
 else if(id==0x277){if(!rd(0x2804,&value))return false;}
 else if(!nested_capability(id,&value))return false;
 g[0]=(uint32_t)value;g[3]=value>>32;
 return wr(0x681e,rip+len);
}
static void nested_drop_all(bool keep_suspended){
 if(!firmware_vm.nested_enabled)return;
 for(unsigned i=0;i<FW_CPU_COUNT;i++){
  firmware_vm.nested_current=&firmware_vm.nested[i];
  if(keep_suspended&&firmware_vm.nested_current->entry.suspended)continue;
  nested_drop_cpu();
  nested_drop_ept();
 }
 firmware_vm.nested_current=firmware_vm.nested;
}
