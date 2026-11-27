/* Fixed, pinned Windows vCPUs. Keep the VMX MSR lists out of guest RAM.
 * The software bank remains authoritative between entries, including for
 * emulated WRMSR. SWAPGS can change KERNEL_GS_BASE while the guest runs. */
struct win_msr_slot {uint32_t msr,reserved;uint64_t value;};
struct win_msr_lists {
 struct win_msr_slot guest[LVS_MSR_COUNT],host[LVS_MSR_COUNT];
};
static uint64_t win_slice;
static struct {uint64_t page,slice;struct win_msr_lists *active;} win_lists[SYLE_M2_VCPU_COUNT];
#ifdef SYLE_M2_NESTED
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa){
 if(id>=SYLE_M2_VCPU_COUNT||!win_lists[id].active)return false;
 *guest_pa=win_lists[id].page;
 *host_pa=win_lists[id].page+sizeof win_lists[id].active->guest;
 return true;
}
#endif
static bool win_bind_lists(unsigned id){
 uint64_t page=win_lists[id].page;
 if(!page)win_lists[id].page=page=pmm_alloc_page();
 if(!page)return false;
 struct win_msr_lists *list=paging_phys_to_virt(page);
 if(!list)return false;
 for(unsigned i=0;i<LVS_MSR_COUNT;i++){
  list->host[i]=list->guest[i]=(struct win_msr_slot){.msr=lvs_msr_ids[i]};
 }
 /* Exit-store, exit-load, entry-load. Reprogram after a vCPU reset. */
 if(!irq_write(0,0x2006,page)||!irq_write(0,0x2008,page+sizeof list->guest)||
    !irq_write(0,0x200a,page)||!irq_write(0,0x400e,LVS_MSR_COUNT)||
    !irq_write(0,0x4010,LVS_MSR_COUNT)||!irq_write(0,0x4014,LVS_MSR_COUNT))return false;
 win_lists[id].slice=0;win_lists[id].active=list;
 return true;
}
static enum lvs_result win_switch_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 struct win_msr_lists *list=win_lists[id].active;
 if(!list)return lvs_run(s,o);
 if(!s->ready||!s->guest_valid||s->host_dirty)return LVS_BAD_STATE;
 if(!o->save_fx(o->ctx,s->host.fx))return LVS_CAPTURE_FAILED;
 for(unsigned i=0;i<LVS_MSR_COUNT;i++){
  /* The same pinned owner restores this bank on every exit. No host
   * code in the bounded management slice changes these MSRs. */
  if(win_lists[id].slice!=win_slice){
   if(!o->read_msr(o->ctx,lvs_msr_ids[i],&s->host.msr[i]))return LVS_CAPTURE_FAILED;
   list->host[i].value=s->host.msr[i];
  }
  list->guest[i].value=s->guest.msr[i];
 }
 win_lists[id].slice=win_slice;
 s->owner=*o;s->host_dirty=true;
 if(!o->load_fx(o->ctx,s->guest.fx)||!o->enter(o->ctx))
  return lvs_restore_host(s,o)?LVS_ENTRY_FAILED:LVS_HOST_DIRTY;
 for(unsigned i=0;i<LVS_MSR_COUNT;i++)s->guest.msr[i]=list->guest[i].value;
 if(!o->save_fx(o->ctx,s->guest.fx)){
  s->guest_valid=false;
  return lvs_restore_host(s,o)?LVS_GUEST_CAPTURE_FAILED:LVS_HOST_DIRTY;
 }
 if(!o->load_fx(o->ctx,s->host.fx))return LVS_HOST_DIRTY;
 s->host_dirty=false;
 return LVS_EXIT;
}
