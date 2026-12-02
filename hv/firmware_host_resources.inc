/* Instance ownership: callbacks run on the management CPU and restore its
 * caller context on every recoverable path. Partial acquisition is retained
 * until the instance controller calls release; VM teardown runs first. */
static int fmg_acquire_cpus(void *ctx){
 if(ctx!=&host_pool||host_pool.resources_started||firmware_vm.control.owned)return 1;
 struct host_context saved=fmg_enter();int result=1;
 host_pool.baseline_pages=pmm_get_stats().allocated_pages;
 host_pool.resources_started=true;
 if(!firmware_cpu_reset_closed(&host_pool.bsp))goto done;
#ifdef SYLE_M2_HOST_PARALLEL
 if(!host_pool.count||!lvb_bind_owned(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops,false)||
    !lvb_is_owner(&host_pool.bsp.backend)||host_pool.bsp.backend.apic_id!=host_pool.bsp_id)goto done;
#else
 if(!lvb_bind(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops))goto done;
#endif
 if(!enable()||!lvh_open_cpu(&host_pool.bsp.host,&host_pool.bsp.ops))goto done;
#ifdef SYLE_M2_HOST_PARALLEL
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(!fmp_call(id,FMP_ACQUIRE,0,0))goto done;
#endif
 host_pool.resources_ready=true;result=0;
 done:fmg_leave(&saved);return result;
}
static int fmg_release_cpus(void *ctx){
 if(ctx!=&host_pool||firmware_vm.control.owned||firmware_vm.bsp.state.host_dirty)return 1;
 struct host_context saved=fmg_enter();int result=1;
 host_pool.resources_ready=false;
 if(!host_pool.resources_started){result=0;goto done;}
#ifdef SYLE_M2_HOST_PARALLEL
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct firmware_cpu_session *s=&host_pool.aps[id-1].session;
  if((s->backend.bound||s->control.vmxe_changed)&&!fmp_call(id,FMP_CLOSE,0,0))goto done;
 }
#endif
 if(!close_bsp_cpu())goto done;
 if(pmm_get_stats().allocated_pages!=host_pool.baseline_pages)goto done;
 host_pool.resources_started=false;result=0;
 done:fmg_leave(&saved);return result;
}
static const struct hv_instance_resources fmg_resources={fmg_acquire_cpus,fmg_release_cpus};
