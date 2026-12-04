/* Fixed, pinned Windows vCPUs. Keep the VMX MSR lists out of guest RAM.
 * The software bank remains authoritative between entries, including for
 * emulated WRMSR. SWAPGS can change KERNEL_GS_BASE while the guest runs. */
static uint64_t win_slice;
static struct {uint64_t page,slice;struct hv_msr_lists *active;} win_lists[FW_CPU_CAPACITY];
#ifdef SYLE_NESTED_VMX
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa){
 if(id>=FW_CPU_COUNT||!win_lists[id].active)return false;
 *guest_pa=win_lists[id].page;
 *host_pa=win_lists[id].page+sizeof win_lists[id].active->guest;
 return true;
}
#endif
static bool win_bind_lists(unsigned id){
 uint64_t page=win_lists[id].page;
 if(!page)win_lists[id].page=page=pmm_alloc_page();
 if(!page)return false;
 struct hv_msr_lists *list=paging_phys_to_virt(page);
 if(!list)return false;
 for(unsigned i=0;i<LVS_MSR_COUNT;i++){
  list->host[i]=list->guest[i]=(struct hv_msr_slot){.msr=lvs_msr_ids[i]};
 }
 /* Exit-store, exit-load, entry-load. Reprogram after a vCPU reset. */
 if(!irq_write(0,0x2006,page)||!irq_write(0,0x2008,page+sizeof list->guest)||
    !irq_write(0,0x200a,page)||!irq_write(0,0x400e,LVS_MSR_COUNT)||
    !irq_write(0,0x4010,LVS_MSR_COUNT)||!irq_write(0,0x4014,LVS_MSR_COUNT))return false;
 win_lists[id].slice=0;win_lists[id].active=list;
 return true;
}
static enum lvs_result win_switch_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 if(id>=FW_CPU_COUNT)return LVS_BAD_STATE;
 if(!win_lists[id].active)return syle_hvcpu_run_raw(s,o);
 return syle_hvcpu_run_list(s,o,win_lists[id].active,&win_lists[id].slice,win_slice);
}
