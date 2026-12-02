/* Opt-in BSP-only diagnostic. Step native instructions so the hardware
 * performs MOV CR8 and updates the virtual APIC page exactly as usual. */
static struct {
 bool active,high_halt_reported;
 unsigned sequence,steps,count,lost,calls,entry_tpr,reported_classes;
 struct {uint64_t ip,target;} last_calls[16];
 uint64_t interrupted_ip,interrupted_sp,handler_ip,iret_ip;
 struct {uint64_t ip,value; unsigned before,after;} writes[128];
} e1_trace;

static void e1_report(const char *boundary,uint64_t ip,uint64_t sp){
 log_text("PERF.E1 boundary=");log_text(boundary);
 log_text(" sequence=");log_hex(e1_trace.sequence);
 log_text(" entry_tpr=");log_hex(e1_trace.entry_tpr);
 log_text(" interrupted_ip=");log_hex(e1_trace.interrupted_ip);
 log_text(" handler_ip=");log_hex(e1_trace.handler_ip);
 log_text(" iret_ip=");log_hex(e1_trace.iret_ip);
 log_text(" interrupted_sp=");log_hex(e1_trace.interrupted_sp);
 log_text(" ip=");log_hex(ip);log_text(" sp=");log_hex(sp);
 log_text(" tpr=");log_hex(*firmware_vm.bsp.tpr.value);
 log_text(" steps=");log_hex(e1_trace.steps);
 log_text(" lost=");log_hex(e1_trace.lost);log_text("\n");
 if(boundary[0]=='h'){
  unsigned first=e1_trace.calls>16?e1_trace.calls-16:0;
  for(unsigned i=first;i<e1_trace.calls;i++){
   log_text("PERF.E1_CALL ip=");log_hex(e1_trace.last_calls[i%16].ip);
   log_text(" target=");log_hex(e1_trace.last_calls[i%16].target);log_text("\n");
  }
 }
 for(unsigned i=0;i<e1_trace.count;i++){
  log_text("PERF.E1_CR8 rip=");log_hex(e1_trace.writes[i].ip);
  log_text(" value=");log_hex(e1_trace.writes[i].value);
  log_text(" before=");log_hex(e1_trace.writes[i].before);
  log_text(" readback=");log_hex(e1_trace.writes[i].after);log_text("\n");
 }
}

static enum lvs_result e1_run(struct lvs_state *s,const struct lvs_ops *o){
 uint64_t entry,primary,ip,sp;
 if(!rd(0x4016,&entry))return LVS_BAD_STATE;
 bool start=entry==UINT64_C(0x800000e1)&&firmware_vm.bsp.tpr.value;
 if(!start&&!e1_trace.active)return win_switch_run(0,s,o);
 if(!rd(0x681e,&ip)||!rd(0x681c,&sp)||!rd(0x4002,&primary)||
    !(host_pool.bsp.host.caps.primary&(UINT64_C(1)<<59))||(primary&(1u<<27)))return LVS_BAD_STATE;
 if(start){
  if(e1_trace.active)e1_report("superseded",ip,sp);
  e1_trace.active=true;e1_trace.sequence++;e1_trace.count=0;e1_trace.calls=0;e1_trace.high_halt_reported=false;
  e1_trace.entry_tpr=*firmware_vm.bsp.tpr.value;
  e1_trace.handler_ip=e1_trace.iret_ip=0;
  e1_trace.steps=e1_trace.lost=0;e1_trace.interrupted_ip=ip;e1_trace.interrupted_sp=sp;
 }
 if(!wr(0x4002,primary|(1u<<27)))return LVS_BAD_STATE;
 enum lvs_result result=LVS_BAD_STATE;
 /* Yield periodically so APs and virtual time continue to progress. */
 for(unsigned burst=0;burst<32;burst++){
  uint8_t bytes[15]={0};
  unsigned n=entry?0:io_instruction_fetch(ip,bytes);
  bool mov=n>=4&&(bytes[0]&0xf4)==0x44&&bytes[1]==0x0f&&bytes[2]==0x22&&
           (bytes[3]&0xf8)==0xc0;
  bool iret=n&&(bytes[0]==0xcf||(n>=2&&bytes[0]==0x48&&bytes[1]==0xcf));
  uint64_t value=0,next=0,next_sp=0,reason;
  unsigned before=*firmware_vm.bsp.tpr.value;
  if(!entry&&!n)e1_trace.lost++;
  if(mov&&!vcpu_reg_read(firmware_vm.bsp.native.gpr,(bytes[3]&7)|((bytes[0]&1)<<3),&value)){result=LVS_BAD_STATE;break;}
  result=win_switch_run(0,s,o);
  if(result!=LVS_EXIT||firmware_vm.bsp.native.entry_status!=1)break;
  if(!rd(0x4402,&reason)||!rd(0x681e,&next)||!rd(0x681c,&next_sp)){result=LVS_BAD_STATE;break;}
  e1_trace.steps++;
  if(start&&entry&&reason==37)e1_trace.handler_ip=next;
  if(n>=5&&bytes[0]==0xe8&&reason==37){
   unsigned slot=e1_trace.calls++%16;
   e1_trace.last_calls[slot].ip=ip;e1_trace.last_calls[slot].target=next;
  }
  if(mov&&next==ip+4){
   if(e1_trace.count<128){
    unsigned i=e1_trace.count++;
    e1_trace.writes[i].ip=ip;e1_trace.writes[i].value=value;
    e1_trace.writes[i].before=before;e1_trace.writes[i].after=*firmware_vm.bsp.tpr.value;
   }else e1_trace.lost++;
  }
  if(iret&&next==e1_trace.interrupted_ip&&next_sp==e1_trace.interrupted_sp){
   e1_trace.iret_ip=ip;
   unsigned class_bit=1u<<(e1_trace.entry_tpr>>4);
   if(!(e1_trace.reported_classes&class_bit)||*firmware_vm.bsp.tpr.value!=e1_trace.entry_tpr){
    e1_report("iret",next,next_sp);
    e1_trace.reported_classes|=class_bit;
   }
   e1_trace.active=false;
  }else if(reason==12&&*firmware_vm.bsp.tpr.value>=0xe0&&!e1_trace.high_halt_reported){
   e1_report("hlt_before_return",next,next_sp);e1_trace.high_halt_reported=true;
  }
  if(reason!=37||entry||!e1_trace.active||burst==31)break;
  ip=next;firmware_vm.bsp.native.resume=1;firmware_vm.bsp.native.entry_status=UINT32_MAX;
 }
 if(!wr(0x4002,primary))return LVS_BAD_STATE;
 return result;
}
