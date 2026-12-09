#include "../core/firmware_host_pool.h"
#include <assert.h>
#include <stdio.h>
#define FW_CPU_COUNT 4u
static struct firmware_host_pool host_pool;
#include "../../hvpp/hv/host/host_pool.h"
static bool fmg_vmcs_selected(void){return syle_hv_host_pool_vmcs_selected(&host_pool,FW_CPU_COUNT);}
static void select_vmcs(struct firmware_cpu_session *s,uint64_t page){
 s->host.cpu.active=true;s->backend.bound=true;s->backend.active=true;s->backend.current=page;
}
int main(void){
#ifdef SYLE_HOST_PARALLEL
 host_pool.count=2;
#endif
 select_vmcs(&host_pool.bsp,0);assert(!fmg_vmcs_selected());
 select_vmcs(&host_pool.bsp,0x2000);assert(fmg_vmcs_selected());
#ifdef SYLE_HOST_PARALLEL
 host_pool.selected=1;assert(!fmg_vmcs_selected());
 select_vmcs(&host_pool.aps[0].session,0x3000);assert(fmg_vmcs_selected());
 host_pool.bsp.backend.current=0;assert(fmg_vmcs_selected());
 host_pool.aps[0].session.backend.current=0;assert(!fmg_vmcs_selected());
 host_pool.selected=2;assert(!fmg_vmcs_selected());
 select_vmcs(&host_pool.bsp,0x4000);assert(fmg_vmcs_selected());
 host_pool.selected=FW_CPU_COUNT;assert(!fmg_vmcs_selected());
 host_pool.selected=0;host_pool.count=0;assert(!fmg_vmcs_selected());
#endif
 puts("diagnostic VMCS: retained CPU is insufficient; selected BSP/AP owner determines field availability PASS");
}
