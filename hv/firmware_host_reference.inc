/* The outer hypervisor supplies one reference page for the Syle VM.
 * Only the BSP samples it; AP VMCS operations go through the mailbox. */
extern bool lvn_read_reference_tsc_page_msr(uint64_t*);
extern bool lvn_write_reference_tsc_page_msr(uint64_t);

static uint32_t m2_hv_ref_read(const struct firmware_reference_clock *clock,struct firmware_reference_sample *sample){
 const struct m2_hv_tsc_page *p=clock->view;
 if(!p)return 0;
 uint32_t seq=__atomic_load_n(&p->sequence,__ATOMIC_ACQUIRE);
 if(!seq)return 0;
 uint64_t scale=__atomic_load_n(&p->scale,__ATOMIC_RELAXED);
 uint64_t offset=__atomic_load_n(&p->offset,__ATOMIC_RELAXED);
 uint32_t a,d;
 __asm__ volatile("lfence;rdtsc;lfence":"=a"(a),"=d"(d)::"memory");
 if(!scale||seq!=__atomic_load_n(&p->sequence,__ATOMIC_ACQUIRE))return 0;
 sample->tsc=((uint64_t)d<<32)|a;
 sample->scale=scale;
 sample->ticks=(uint64_t)(((__uint128_t)sample->tsc*scale)>>64)+offset;
 return seq;
}


#if defined(SYLE_M2_L2_TSC_SCALING) || defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
static bool m2_hv_ref_sequence_valid(uint32_t sequence){
 if(host_pool.reference_clock.closing||!sequence||sequence!=host_pool.reference_clock.verified_sequence)return false;
 if(!host_pool.reference_clock.view)return true;
 return __atomic_load_n(&host_pool.reference_clock.view->sequence,__ATOMIC_ACQUIRE)==sequence;
}
#endif

extern bool linux_host_clock_native_tsc_scale(uint64_t *scale_out);

static void *m2_hv_ref_map(uint64_t page){return paging_phys_to_virt(page);}
static bool m2_hv_ref_release(uint64_t page){return pmm_free_page(page)!=0;}
static const struct firmware_reference_clock_ops reference_ops={
 .allocate=pmm_alloc_page,.map=m2_hv_ref_map,.write=lvn_write_reference_tsc_page_msr,
 .release=m2_hv_ref_release,.read=m2_hv_ref_read
};

static bool m2_hv_ref_start(struct lhcr_source *source,uint64_t last){
 if(host_pool.reference_clock.page||host_pool.reference_clock.view||host_pool.reference_clock.verified_sequence||
    host_pool.reference_clock.closing||source->sample==frc_sample)return false;
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d)
                  :"a"(1u),"c"(0):"memory");
 if(c&(1u<<31)){
  __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d)
                   :"a"(0x40000003u),"c"(0):"memory");
  uint64_t previous;
  if((a&(1u<<9))&&lvn_read_reference_tsc_page_msr(&previous)&&!previous){
   return frc_page_start(&host_pool.reference_clock,source,last,&reference_ops);
  }
 }
 uint64_t tsc_scale=0;
 if(linux_host_clock_native_tsc_scale(&tsc_scale)){
#if defined(SYLE_M2_L2_TSC_SCALING) || defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
  const uint64_t multiplier=(tsc_scale>>16)+((tsc_scale&0xffff)>=0x8000);
  uint32_t lo,hi;
  __asm__ volatile("lfence;rdtsc;lfence":"=a"(lo),"=d"(hi)::"memory");
  uint64_t tsc=((uint64_t)hi<<32)|lo;
  uint64_t ticks=(uint64_t)(((__uint128_t)tsc*tsc_scale)>>64);
  host_pool.reference_clock.vmx_multiplier=multiplier;
  host_pool.reference_clock.vmx_offset=ticks-(uint64_t)(((__uint128_t)tsc*multiplier)>>48);
#endif
  host_pool.reference_clock.view=0;
  host_pool.reference_clock.page=0;
  host_pool.reference_clock.last=last;
  host_pool.reference_clock.verified_sequence=1;
 }
 return true;
}

static bool m2_hv_ref_stop(struct lhcr_source *source){
 return frc_stop(&host_pool.reference_clock,source,&reference_ops);
}
