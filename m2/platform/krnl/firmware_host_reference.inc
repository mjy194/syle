/* The outer hypervisor supplies one reference page for the Syle VM.
 * Only the BSP samples it; AP VMCS operations go through the mailbox. */
struct m2_hv_tsc_page {
 uint32_t sequence,reserved;
 uint64_t scale,offset;
};
static struct {
 struct lhcr_source fallback;
 const struct m2_hv_tsc_page *view;
 uint64_t page,last,fast_reads;
 uint32_t verified_sequence;
#if defined(SYLE_M2_L2_TSC_SCALING) || defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
 uint64_t vmx_multiplier,vmx_offset;
#endif
} m2_hv_ref;
extern bool lvn_read_reference_tsc_page_msr(uint64_t*);
extern bool lvn_write_reference_tsc_page_msr(uint64_t);

struct m2_hv_reference_sample {
 uint64_t ticks,tsc,scale;
};

static uint32_t m2_hv_ref_read(struct m2_hv_reference_sample *sample){
 const struct m2_hv_tsc_page *p=m2_hv_ref.view;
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

static bool m2_hv_ref_sample(void *arg,struct lhc_sample *sample){
 (void)arg;
 const struct lhcr_source *slow=&m2_hv_ref.fallback;
 struct m2_hv_reference_sample ref;
 uint32_t seq=m2_hv_ref_read(&ref);
 if(seq&&ref.ticks>=m2_hv_ref.last){
  if(m2_hv_ref.verified_sequence!=seq){
   struct lhc_sample before,after;
   if(!slow->sample(slow->ctx,&before))return false;
   seq=m2_hv_ref_read(&ref);
   if(!slow->sample(slow->ctx,&after))return false;
   if(!seq||ref.ticks<before.tsc||ref.ticks>after.tsc||ref.ticks<m2_hv_ref.last){
    m2_hv_ref.verified_sequence=0;
    if(after.tsc<m2_hv_ref.last)return false;
    *sample=after;m2_hv_ref.last=after.tsc;return true;
   }
#if defined(SYLE_M2_L2_TSC_SCALING) || defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
   /* The reference page uses 64 fractional bits, VMX uses 48. Anchor the
    * rounded multiplier to the same verified reference sample on every CPU. */
   const uint64_t multiplier=(ref.scale>>16)+((ref.scale&0xffff)>=0x8000);
   m2_hv_ref.vmx_multiplier=multiplier;
   m2_hv_ref.vmx_offset=ref.ticks-(uint64_t)(((__uint128_t)ref.tsc*multiplier)>>48);
#endif
   m2_hv_ref.verified_sequence=seq;
  }
  *sample=(struct lhc_sample){ref.ticks,slow->properties.epoch,slow->properties.cpu};
  m2_hv_ref.last=ref.ticks;m2_hv_ref.fast_reads++;
  return true;
 }
 /* Sequence zero is expected before the outer hypervisor publishes the
  * page. It can also invalidate the conversion while updating the clock. */
 m2_hv_ref.verified_sequence=0;
 if(!slow->sample(slow->ctx,sample)||sample->tsc<m2_hv_ref.last)return false;
 m2_hv_ref.last=sample->tsc;
 return true;
}

#if defined(SYLE_M2_L2_TSC_SCALING) || defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
static bool m2_hv_ref_sequence_valid(uint32_t sequence){
 if(!sequence||sequence!=m2_hv_ref.verified_sequence)return false;
 if(!m2_hv_ref.view)return true;
 return __atomic_load_n(&m2_hv_ref.view->sequence,__ATOMIC_ACQUIRE)==sequence;
}
#endif

extern bool linux_host_clock_native_tsc_scale(uint64_t *scale_out);

static bool m2_hv_ref_start(struct lhcr_source *source,uint64_t last){
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d)
                  :"a"(1u),"c"(0):"memory");
 if(c&(1u<<31)){
  __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d)
                   :"a"(0x40000003u),"c"(0):"memory");
  uint64_t previous;
  if((a&(1u<<9))&&lvn_read_reference_tsc_page_msr(&previous)&&!previous){
   uint64_t page=pmm_alloc_page();
   if(!page)return true;
   uint8_t *view=paging_phys_to_virt(page);
   if(!view)return pmm_free_page(page)!=0;
   for(unsigned i=0;i<4096;i++)view[i]=0;
   if(!lvn_write_reference_tsc_page_msr(page|1u))return pmm_free_page(page)!=0;
   m2_hv_ref.fallback=*source;
   m2_hv_ref.view=(const struct m2_hv_tsc_page*)view;
   m2_hv_ref.page=page;m2_hv_ref.last=last;
   source->sample=m2_hv_ref_sample;
   return true;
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
  m2_hv_ref.vmx_multiplier=multiplier;
  m2_hv_ref.vmx_offset=ticks-(uint64_t)(((__uint128_t)tsc*multiplier)>>48);
#endif
  m2_hv_ref.view=0;
  m2_hv_ref.page=0;
  m2_hv_ref.last=last;
  m2_hv_ref.verified_sequence=1;
 }
 return true;
}

static bool m2_hv_ref_stop(void){
 if(!m2_hv_ref.page){
  m2_hv_ref=(__typeof__(m2_hv_ref)){0};
  return true;
 }
 if(!lvn_write_reference_tsc_page_msr(0)||!pmm_free_page(m2_hv_ref.page))return false;
 m2_hv_ref=(__typeof__(m2_hv_ref)){0};
 return true;
}
