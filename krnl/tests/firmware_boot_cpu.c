#include "../../hv/firmware_boot_cpu.h"
#include "../../hv/firmware_cpu_mode.h"
#include <assert.h>
#include <stdio.h>
int main(void){assert(fboot_preemption_resume(52,0x33,0x202,0,0,0x400,0,0));assert(!fboot_preemption_resume(52,0x31,0x202,0,0,0x400,0,0));assert(!fboot_preemption_resume(52,0x33,0x202,0,0,0x400,0x80000020,0));

 struct fcp_host h={.basic_edx=0x0780a3fd,.extended_edx=0x20000800,.max_basic=1,.max_extended=0x80000008,.physical_bits=36,.virtual_bits=48};
 struct fcp_result r;assert(fboot_query(&h,true,1,0,&r)&&(r.d&0x2008)==0x2008);
 assert(fboot_query(&h,true,0,0,&r)&&r.a==0x15);
 assert(fboot_query(&h,true,0x15,0,&r)&&r.a==1&&r.b==1&&r.c==10000000);
#ifndef SYLE_WINDOWS_GUEST
 assert(fboot_query(&h,true,7,0,&r)&&!r.a&&!r.b&&!r.c&&!r.d);
#endif
 assert(fboot_query(&h,true,0x80000001,0,&r)&&(r.d&0x20000800)==0x20000800);
#ifdef SYLE_WINDOWS_GUEST
 assert(!(r.d&(1u<<20))&&!r.c);
 struct win_cpu_identity identity={.signature=0xa06a4,.brand={{1,2,3,4},{5,6,7,8},{9,10,11,12}}};
 struct fcp_result reported={0x600,22u<<16,13,17};
 win_report_cpu_identity(&identity,1,&reported);
 assert(reported.a==identity.signature&&reported.b==(22u<<16)&&reported.c==13&&reported.d==17);
 for(unsigned i=0;i<3;i++){
  win_report_cpu_identity(&identity,0x80000002u+i,&reported);
  assert(reported.a==4*i+1&&reported.b==4*i+2&&reported.c==4*i+3&&reported.d==4*i+4);
 }
 win_report_cpu_identity(&identity,0xb,&reported);
 assert(reported.a==9&&reported.d==12);
 assert(fboot_query(&h,true,7,0,&r)&&!r.a&&r.b==2&&!r.c&&!r.d);
 assert(fboot_query(&h,true,7,1,&r)&&!r.b);
 assert(fboot_query(&h,true,0x80000007,0,&r)&&r.d==(1u<<8));
 assert(!fboot_query(&h,false,0x80000007,0,&r));
 h.extended_edx|=1u<<20;h.extended_ecx=UINT32_MAX;h.basic_ecx=UINT32_MAX;
 assert(fboot_query(&h,true,0x80000001,0,&r)&&(r.d&(1u<<20))&&r.c==0x101);
 assert(fboot_query(&h,true,1,0,&r)&&r.c==0x982201);
 const unsigned mem_features=(1u<<12)|(1u<<14)|(1u<<16);
 h.basic_edx&=~mem_features;
 assert(fboot_query(&h,true,1,0,&r)&&!(r.d&mem_features));
 h.basic_edx|=mem_features;
 assert(fboot_query(&h,true,1,0,&r)&&(r.d&mem_features)==mem_features);
 h.basic_edx|=1u<<19;h.clflush_units=8;
 assert(fboot_query(&h,true,1,0,&r)&&(r.d&(1u<<19))&&((r.b>>8)&255)==8);
 h.clflush_units=0;assert(fboot_query(&h,true,1,0,&r)&&!(r.d&(1u<<19)));
 h.basic_ecx=0;assert(fboot_query(&h,true,1,0,&r)&&!r.c);
 win_xstate_cpuid(1,0,FCM_EXTRA,0,&r);
 assert(r.c==(1u<<26));
 win_xstate_cpuid(1,0,FCM_EXTRA,FCM_OSXSAVE,&r);
 assert(r.c==((1u<<26)|(1u<<27)));
 r=(struct fcp_result){0};win_xstate_cpuid(13,0,FCM_EXTRA,0,&r);
 assert(r.a==3&&r.b==576&&r.c==576&&!r.d);
 uint32_t bank=1;
 assert(fcm_xcr0_write(&bank,0,3)&&bank==3);
 assert(!fcm_xcr0_write(&bank,1,1)&&!fcm_xcr0_write(&bank,0,2)&&
        !fcm_xcr0_write(&bank,0,7)&&!fcm_xcr0_write(&bank,0,UINT64_C(1)<<32)&&bank==3);
#endif
 h.extended_edx&=~0x800u;assert(!fboot_query(&h,true,1,0,&r));h.extended_edx|=0x800;
 assert(!fboot_query(&h,false,1,0,&r));assert(fboot_efer_allowed(0x501)&&!fboot_efer_allowed(0xd01));
 struct cpu_control_state s={.cr0=0x80010033,.cr3=0x1000,.cr4=0x660,.efer=0x500,.ia32e=true},n;
 assert(fcm_write(&s,128u<<20,FCM_CR4,0x30,&n)&&n.cr4==0x30);
 assert(fcm_write(&n,128u<<20,FCM_CR4,0xb0,&s)&&s.cr4==0xb0);
 assert(fcm_write(&s,128u<<20,FCM_EFER,0x501,&n)&&n.efer==0x501);
 assert(!fcm_write(&n,128u<<20,FCM_CR4,0x1030,&s));
 const uint8_t cr[]={0x0f,0x22,0xe1};assert(fboot_cr_encoding(0x104,3,cr,3));
 assert(!fboot_cr_encoding(4,3,cr,3));assert(!fboot_cr_encoding(0x104,4,cr,3));
 const uint8_t raise_irql[]={0x44,0x0f,0x22,0xc1},read_irql[]={0x45,0x0f,0x20,0xc0};
 assert(fboot_cr_encoding(0x108,4,raise_irql,4)&&!fboot_cr_encoding(0x8,4,raise_irql,4));
 assert(fboot_cr_encoding(0x818,4,read_irql,4)&&!fboot_cr_encoding(0x808,4,read_irql,4));
 puts("firmware/Linux fixed CPU PSE/PGE/SYSCALL exposure and CR4/EFER gates PASS");
}
