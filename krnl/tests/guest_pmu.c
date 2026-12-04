/* Exercise the production entry transaction against deterministic CPU/VMCS operations. */
#include "../../hvpp/hv/vmx/cpu_native.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static uint64_t msr[0x500], vmcs[0x4013];
static unsigned write_cursor,fail_write;
static bool guest_ran=true;
static void cpuid(uint32_t leaf,uint32_t *a,uint32_t *b,uint32_t *c,uint32_t *d){
 *a=leaf==0?0xa:GPM_CPUID_EAX;*b=*c=*d=0;
}
static bool lvn_read_raw(void *c,uint32_t n,uint64_t *v){
 (void)c;assert(n<0x500);*v=msr[n];return true;
}
static bool lvn_write_raw(void *c,uint32_t n,uint64_t v){
 (void)c;assert(n<0x500);if(++write_cursor==fail_write)return false;
 msr[n]=v;return true;
}
static bool pmu_vmread(uint64_t f,uint64_t *v){assert(f<0x4013);*v=vmcs[f];return true;}
static bool pmu_vmwrite(uint64_t f,uint64_t v){
 assert(f<0x4013);if(++write_cursor==fail_write)return false;vmcs[f]=v;return true;
}
static bool lvn_enter_raw(void *c){
 (void)c;
 assert(vmcs[0x4012]&(1u<<13));assert(vmcs[0x400c]&(1u<<12));
 assert(!msr[0x38f]);
 assert(vmcs[0x2808]==3&&!vmcs[0x2c04]);
 assert(msr[0x186]==0x43003c&&msr[0x187]==0x4300c0);
 if(guest_ran){msr[0xc1]=183;msr[0xc2]=52;}
 return guest_ran;
}
#include "cpu_pmu.inc"
int main(void){
 struct lvn_context a={0},b={0};
 uint64_t value;
 assert(!lvn_pmu_probe(&a));
 msr[0x484]=UINT64_C(1)<<45;msr[0x483]=UINT64_C(1)<<44;
 assert(lvn_pmu_probe(&a));
 msr[0x187]=1;assert(!lvn_pmu_probe(&a));msr[0x187]=0;
 gpm_reset(&a.pmu);gpm_reset(&b.pmu);
 value=1;
 assert(gpm_guest_msr(&b.pmu,false,0x38f,true,&value)==GPM_OK);
 assert(a.pmu.global==3&&b.pmu.global==1);
 value=4;
 assert(gpm_guest_msr(&b.pmu,false,0x38f,true,&value)==GPM_GP);
 assert(gpm_guest_msr(&b.pmu,false,0x38f,false,&value)==GPM_OK&&value==1);
 assert(gpm_guest_msr(&b.pmu,false,0xc1,false,&value)==GPM_UNKNOWN);
 value=0x53003c;assert(gpm_msr(&a.pmu,0x186,true,&value)==GPM_OK);
 value=0x4300c0;assert(gpm_msr(&a.pmu,0x187,true,&value)==GPM_OK);
 value=0xffffffff;assert(gpm_msr(&a.pmu,0xc1,true,&value)==GPM_OK);
 value=4;assert(gpm_msr(&a.pmu,0x38f,true,&value)==GPM_GP&&a.pmu.global==3);
 vmcs[0x4012]=4;vmcs[0x400c]=512;
 for(fail_write=1;fail_write<=6;fail_write++){
  write_cursor=0;assert(!lvn_enter_counted(&a));
  assert(vmcs[0x4012]==4&&vmcs[0x400c]==512&&!vmcs[0x2808]);
  assert(!msr[0x186]&&!msr[0x187]&&a.pmu.counter[0]==GPM_MASK);
 }
 fail_write=0;guest_ran=false;assert(!lvn_enter_counted(&a)&&a.pmu.counter[0]==GPM_MASK);
 guest_ran=true;msr[0x38f]=3;assert(lvn_enter_counted(&a)&&msr[0x38f]==3);
 assert(a.pmu.pmi&&a.pmu.status==1&&a.pmu.counter[0]==182&&a.pmu.counter[1]==52);
 assert(!msr[0xc1]&&!msr[0xc2]&&!msr[0x186]&&!msr[0x187]);
 assert(!b.pmu.counter[0]&&!b.pmu.status);
 assert(!gpm_rdpmc(&a.pmu,true,0,3,0,&value));
 assert(gpm_rdpmc(&a.pmu,true,1,3,256,&value)&&value==52);
 assert(!gpm_rdpmc(&a.pmu,true,2,0,0,&value));
 value=1;assert(gpm_msr(&a.pmu,0x390,true,&value)==GPM_OK&&!a.pmu.status);
 assert(gpm_msr(&a.pmu,0x390,false,&value)==GPM_OK&&!value);
 assert(gpm_msr(&a.pmu,0x38f,true,&value)==GPM_OK&&!gpm_event(&a.pmu,0));
 puts("PMU entry, isolation, overflow, privilege and rollback passed");
}
