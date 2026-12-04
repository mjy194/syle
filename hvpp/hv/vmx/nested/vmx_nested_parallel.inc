/* Join one VMCS02 per distinct physical owner. Restore each peer's
 * previous current VMCS before the L1 scheduler can rotate that owner. */
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 struct nested_l1_context *group[1+HOST_AP_LIMIT]={0};
 uint64_t previous_page[1+HOST_AP_LIMIT]={0};
 unsigned previous_resume[1+HOST_AP_LIMIT];
 enum lvs_result result[1+HOST_AP_LIMIT];
 bool valid_exit[1+HOST_AP_LIMIT]={0};
 unsigned local_id=local-firmware_vm.nested;
 unsigned local_owner=fmp_owner(local_id);
 group[local_owner]=local;
 for(unsigned offset=1;pair&&offset<FW_CPU_COUNT;offset++){
  unsigned id=(local_id+offset)%FW_CPU_COUNT,owner=fmp_owner(id);
  struct nested_l1_context *peer=&firmware_vm.nested[id];
  if(group[owner]||!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched||(id&&peer->pause_backoff))continue;
#ifdef SYLE_M2_L2_TSC_SCALING
  if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))continue;
#endif
  uint64_t ticks;
  if(!nested_preempt_ticks(peer,&ticks))fatal();
  uint64_t current=owner?host_pool.aps[owner-1].session.backend.current:host_pool.bsp.backend.current;
  if(owner){
   if(!fmp_call(owner,FMP_SWITCH,current,peer->cpu.page)||
      !fmp_call(owner,FMP_WRITE,0x482e,ticks))fatal();
  }else if(!lvb_switch_current(&host_pool.bsp.backend,current,peer->cpu.page)||
           !host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,0x482e,ticks))fatal();
  group[owner]=peer;
  previous_page[owner]=current;
  previous_resume[owner]=peer->l1_native->resume;
  peer->l1_native->resume=peer->cpu.launched;
 }
 for(unsigned owner=1;owner<FMP_HOST_CPUS;owner++)
  if(group[owner])fmp_submit(&host_pool.aps[owner-1],FMP_RUN,1,group[owner]-firmware_vm.nested);
 if(group[0]){
  result[0]=firmware_run_cpu((unsigned)(group[0]-firmware_vm.nested),0,group[0]->l1_state,group[0]->l1_ops,0,0);
  if(result[0]==LVS_EXIT&&group[0]->l1_native->entry_status==1){
   uint64_t reason;
   if(!lvb_read(&host_pool.bsp.backend,0x4402,&reason))fatal();
   valid_exit[0]=!(reason>>16);
  }
 }
 for(unsigned owner=1;owner<FMP_HOST_CPUS;owner++){
  if(!group[owner])continue;
  struct fmp_cpu *ap=&host_pool.aps[owner-1];
  if(!fmp_wait(ap))fatal();
  result[owner]=ap->run;
  if(ap->run==LVS_EXIT){
   ap->entries++;
   valid_exit[owner]=!(ap->run_reason>>16);
  }
 }
 uint64_t begin=0,end=UINT64_MAX,max_skew=0;
 unsigned entered=0;
 for(unsigned owner=0;owner<FMP_HOST_CPUS;owner++){
  struct nested_l1_context *peer=group[owner];
  if(!peer)continue;
  if(valid_exit[owner]){
   uint64_t skew=owner?host_pool.aps[owner-1].tsc_uncertainty:0;
   if(skew>max_skew)max_skew=skew;
   if(peer->l1_native->entry_tsc>begin)begin=peer->l1_native->entry_tsc;
   if(peer->l1_native->exit_tsc<end)end=peer->l1_native->exit_tsc;
   entered++;
   for(unsigned earlier=0;earlier<owner;earlier++){
    if(!valid_exit[earlier])continue;
    uint64_t b=earlier?host_pool.aps[earlier-1].tsc_uncertainty:0;
    if(skew>UINT64_MAX-b)continue;
    uint64_t overlap=fmp_overlap(group[earlier]->l1_native,peer->l1_native,skew+b);
    if(!overlap)continue;
    host_pool.aps[owner-1].nested_pairs++;
    host_pool.aps[owner-1].overlap_ticks+=overlap;
    if(earlier){
     host_pool.aps[earlier-1].nested_pairs++;
     host_pool.aps[earlier-1].overlap_ticks+=overlap;
    }
   }
  }
  if(owner==local_owner)continue;
  peer->l1_native->resume=previous_resume[owner];
  peer->entry.outcome=result[owner];peer->entry.prefetched=true;
  if(owner){
   if(!fmp_call(owner,FMP_SWITCH,peer->cpu.page,previous_page[owner]))fatal();
  }else if(!lvb_switch_current(&host_pool.bsp.backend,peer->cpu.page,previous_page[owner]))fatal();
 }
 if(entered==FMP_HOST_CPUS&&end>begin&&end-begin>8192&&
    (end-begin-8192)/2>max_skew)host_pool.all_nested_overlaps++;
 return result[local_owner];
}
