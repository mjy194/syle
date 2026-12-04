/* Guest vCPUs have permanent VMCS owners. The BSP is the only device
 * coordinator. A round runs at most one VMCS on each physical owner and
 * joins all entries before committing receipts or dispatching MMIO/IPIs. */
static bool fmp_open_lanes(void){
 for(unsigned owner=1;owner<FMP_HOST_CPUS && owner<FW_CPU_COUNT;owner++){
  struct fmp_cpu *ap=&host_pool.aps[owner-1];
  if(!fmp_call(owner,FMP_OPEN,0,0)){
   log_text("FMG.HOST_AP_OPEN_FAILED stage=");log_hex(ap->session.host.open_stage);log_text("\n");
   return false;
  }
  if(ap->session.host.cpu.page==host_pool.bsp.host.cpu.page||ap->session.host.vmcs.page==host_pool.bsp.host.vmcs.page||
     ap->session.host.host.tr_base==host_pool.bsp.host.host.tr_base||ap->session.host.host.idt_base==host_pool.bsp.host.host.idt_base)fatal();
  for(unsigned peer=1;peer<owner;peer++){
   const struct lvh_context *other=&host_pool.aps[peer-1].session.host;
   if(ap->session.host.cpu.page==other->cpu.page||ap->session.host.vmcs.page==other->vmcs.page||
      ap->session.host.host.tr_base==other->host.tr_base||ap->session.host.host.idt_base==other->host.idt_base)fatal();
  }
  fmp_calibrate_tsc(owner);
 }
 return true;
}

static bool fmp_release_vcpus(void){
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  struct firmware_ap_cpu *vcpu=&firmware_vm.aps[id-1];
  if(!vcpu->page)continue;
  unsigned owner=fmp_owner(id);
  if(!(owner?fmp_call(owner,FMP_CLEAR,vcpu->page,0):host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,vcpu->page)))return false;
  if(!release(0,vcpu->page))return false;
  vcpu->page=0;
  log_text("FMG.HOST_VCPU id=");log_hex(id);log_text(" owner=");log_hex(owner);
  log_text(" entries=");log_hex(vcpu->entries);log_text("\n");
 }
 return true;
}

#ifdef SYLE_RUNTIME_PARALLEL
static bool fmp_pick_vcpu(unsigned owner,unsigned *selected){
 unsigned first=owner?owner:FMP_HOST_CPUS;
 *selected=0;
 if(first>=FW_CPU_COUNT)return true;
 unsigned count=1+(FW_CPU_COUNT-1-first)/FMP_HOST_CPUS;
 unsigned cursor=firmware_vm.smp.host_cursor[owner];
 for(unsigned scanned=0;scanned<count;scanned++){
  unsigned id=first+cursor*FMP_HOST_CPUS;
  if(++cursor==count)cursor=0;
  struct firmware_ap_cpu *ap=&firmware_vm.aps[id-1];
#ifdef SYLE_NESTED_VMX
  if(firmware_vm.nested_enabled&&firmware_vm.nested[id].pause_backoff){
   firmware_vm.nested[id].pause_backoff--;
   continue;
  }
#endif
  if(ap->pause_until>firmware_vm.bsp.firmware_apic.reference)continue;
  if(!ap->initialized&&!ap->runnable&&ap->halt_if){
   uint64_t now;uint8_t vector;
   if(!linux_lapic_poll(id,&now))return false;
   ap->runnable=guest_apic_select(&ap->execution.lapic,&vector);
  }
  if(ap->runnable){
   *selected=id;
   firmware_vm.smp.host_cursor[owner]=cursor;
   return true;
  }
 }
 return true;
}

static void fmp_runtime_overlap(const unsigned ids[1+HOST_AP_LIMIT],bool bsp){
 const struct lvn_context *ran[1+HOST_AP_LIMIT]={0};
 if(bsp&&firmware_vm.bsp.native.entry_status==1)ran[0]=&firmware_vm.bsp.native;
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  if(!ids[owner])continue;
  const struct lvn_context *entry=&firmware_vm.aps[ids[owner]-1].execution.native;
  if(entry->entry_status==1)ran[owner]=entry;
 }
 uint64_t begin=0,end=UINT64_MAX,uncertainty=0;
 unsigned count=0;
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  if(!ran[owner])continue;
  count++;
  uint64_t skew=owner?host_pool.aps[owner-1].tsc_uncertainty:0;
  if(skew>uncertainty)uncertainty=skew;
  if(ran[owner]->entry_tsc>begin)begin=ran[owner]->entry_tsc;
  if(ran[owner]->exit_tsc<end)end=ran[owner]->exit_tsc;
  for(unsigned peer=0;peer<owner;peer++){
   uint64_t other=peer?host_pool.aps[peer-1].tsc_uncertainty:0;
   if(ran[peer]&&skew!=UINT64_MAX&&other!=UINT64_MAX&&
      fmp_overlap(ran[peer],ran[owner],skew+other))host_pool.aps[owner-1].l1_pairs++;
  }
 }
 if(count==FMP_HOST_CPUS&&end>begin&&end-begin>8192&&
    (end-begin-8192)/2>uncertainty)host_pool.all_l1_overlaps++;
}

static bool fmp_runtime_round(unsigned ids[1+HOST_AP_LIMIT],enum lvs_result *bsp_outcome){
 unsigned vectors[1+HOST_AP_LIMIT]={0};
 enum lvs_result outcomes[1+HOST_AP_LIMIT];
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  if(!ids[owner])continue;
  firmware_vm.selected_ap=ids[owner];
  if(!firmware_ap_sample()||!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
  if(owner&&host_pool.aps[owner-1].entry_write_count)fatal();
  host_pool.stage_entry=owner!=0;
  bool ok=firmware_ap_prepare_entry(&vectors[owner])&&firmware_ap_tsc_update();
  host_pool.stage_entry=false;
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
  if(firmware_ap.tsc_sequence)firmware_vm.smp.scaled_ap_slots++;
 }
 for(unsigned owner=1;owner<FMP_HOST_CPUS;owner++)
  if(ids[owner])fmp_submit(&host_pool.aps[owner-1],FMP_RUN,vectors[owner]?1:2,ids[owner]);
 if(bsp_outcome)*bsp_outcome=firmware_run_cpu(0,0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops,0,0);
 else if(ids[0]){
  firmware_vm.selected_ap=ids[0];
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))fatal();
  outcomes[0]=firmware_run_cpu(firmware_vm.selected_ap,0,&firmware_ap.execution.state,&firmware_ap.execution.state_ops,0,0);
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 }
 for(unsigned owner=1;owner<FMP_HOST_CPUS;owner++){
  if(!ids[owner])continue;
  struct fmp_cpu *ap=&host_pool.aps[owner-1];
  if(!fmp_wait(ap))fatal();
  outcomes[owner]=ap->run;
  if(ap->run==LVS_EXIT)ap->entries++;
 }
 if(!safe())fatal();
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  if(!ids[owner])continue;
  firmware_vm.selected_ap=ids[owner];
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
  bool ok=firmware_ap_collect_exit(outcomes[owner],vectors[owner]);
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
 }
 fmp_runtime_overlap(ids,bsp_outcome&&*bsp_outcome==LVS_EXIT);
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  if(!ids[owner])continue;
  firmware_vm.selected_ap=ids[owner];
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
  bool ok=firmware_ap_dispatch_entry();
#ifdef SYLE_NESTED_VMX
  /* A register-only KVM VMCS access with IF clear can continue on its
   * owner without waiting for the next rotation through the other vCPUs. */
  for(unsigned i=1;i<16&&ok&&firmware_vm.nested_enabled&&firmware_ap.runnable&&
      linux_nested_register_exit(firmware_ap.last_reason);i++)
   ok=firmware_ap_collect_exit(FW_AP_RUN(),0)&&firmware_ap_dispatch_entry();
#endif
  /* The watchdog reads HPET around a TSC sample with interrupts off.
   * Keep the read sequence on this AP before rotating the group. */
  for(unsigned i=0;i<3&&ok&&firmware_ap.runnable&&linux_clock_read_exit(firmware_ap.last_reason);i++)
   ok=firmware_ap_tsc_update()&&firmware_ap_collect_exit(FW_AP_RUN(),0)&&firmware_ap_dispatch_entry();
  /* Linux sends a physical IPI through multiple xAPIC accesses with
   * interrupts disabled. Finish a bounded sequence on the sender before
   * rotating it out, committing every destination before the next entry. */
  for(unsigned i=0;i<16&&ok&&FW_CPU_COUNT>32&&firmware_ap.runnable&&
      firmware_ap.last_reason==48&&(firmware_ap.last_operand==0xfee00300||
                                     firmware_ap.last_operand==0xfee00310);i++){
   uint64_t flags;
   if(!rd(0x6820,&flags)){ok=false;break;}
   if(flags&512)break;
   unsigned vector=0;
   ok=firmware_ap_prepare_entry(&vector)&&firmware_ap_tsc_update();
   if(ok)ok=firmware_ap_collect_exit(FW_AP_RUN(),vector)&&firmware_ap_dispatch_entry();
  }
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
 }
 firmware_vm.selected_ap=1;
 return true;
}

static bool fmp_runtime_group(enum lvs_result *bsp_outcome){
 unsigned ids[1+HOST_AP_LIMIT]={0};
 unsigned first=bsp_outcome?1:0;
 if(!bsp_outcome&&!clock_sync())return false;
 for(unsigned owner=first;owner<FMP_HOST_CPUS;owner++){
  if(!fmp_pick_vcpu(owner,&ids[owner]))return false;
#ifdef SYLE_NESTED_VMX
  if(firmware_vm.nested_enabled&&ids[owner]&&firmware_vm.nested[ids[owner]].entry.suspended){
   firmware_vm.selected_ap=ids[owner];
   if(!firmware_ap_step())return false;
   /* A reflected exit leaves KVM runnable on this same physical owner. */
   if(firmware_vm.nested[ids[owner]].entry.suspended||!firmware_ap.runnable)ids[owner]=0;
   firmware_vm.selected_ap=1;
  }
#endif
#ifdef SYLE_TRACE_L1_LATENCY
  if(ids[owner])l1_latency_slot(ids[owner],true,false,firmware_vm.bsp.firmware_apic.reference);
#endif
 }
#ifdef SYLE_TRACE_L1_LATENCY
 unsigned entered[1+HOST_AP_LIMIT];
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++)entered[owner]=ids[owner];
#endif
 const uint64_t start=firmware_vm.bsp.firmware_apic.reference;
 /* Give an AP time to retire the EOI, timer rearm and interrupt return
  * before rotating through all the other VMCSs owned by its core. */
 const unsigned budget=FW_CPU_COUNT>32?16:4;
 for(unsigned round=0;round<budget;round++){
  unsigned pending=0;
  for(unsigned owner=first;owner<FMP_HOST_CPUS;owner++)pending|=ids[owner];
  if(!pending&&!bsp_outcome)break;
  if(!fmp_runtime_round(ids,bsp_outcome))return false;
  /* The BSP caller must settle its PIC receipt before another
   * clock sync or AP-only round can change shared device state. */
  if(bsp_outcome)break;
  if(!clock_sync())return false;
  if(firmware_vm.bsp.firmware_apic.reference-start>=(FW_CPU_COUNT>32?3500u:1500u))break;
  for(unsigned owner=first;owner<FMP_HOST_CPUS;owner++){
   if(!ids[owner])continue;
   const struct firmware_ap_cpu *ap=&firmware_vm.aps[ids[owner]-1];
   if(
#ifdef SYLE_NESTED_VMX
      (firmware_vm.nested_enabled&&firmware_vm.nested[ids[owner]].entry.suspended)||
#endif
      !ap->runnable||ap->last_reason==40||ap->last_reason==52)ids[owner]=0;
  }
 }
#ifdef SYLE_TRACE_L1_LATENCY
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 for(unsigned owner=first;owner<FMP_HOST_CPUS;owner++)
  if(entered[owner])l1_latency_slot(entered[owner],false,firmware_vm.aps[entered[owner]-1].runnable,sample.tsc);
#endif
 return true;
}
#endif
