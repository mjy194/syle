#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define PAGE 4096u
#define USER_BASE UINT64_C(0x8000000000)
#define RING3_CASE 0
static uint64_t root[512],fault_probe_address,user_entry=USER_BASE;
static unsigned char syscall_stack[32768];
static unsigned stage,enables,entries;
static int enable_result;
static jmp_buf finished;
static void ring3_syscall_entry(void){}
static void exceptions_user_setup(uintptr_t top,void (*entry)(void)){
 assert(stage==0&&top==(uintptr_t)(syscall_stack+sizeof syscall_stack));
 assert(entry==ring3_syscall_entry);stage=1;
}
static void log_text(const char *s){(void)s;}
static uint64_t pmm_alloc_page_above(uint64_t min){assert(stage==1&&min==UINT64_C(0x100000000));return 0;}
static void *paging_phys_to_virt(uint64_t p){(void)p;assert(0);return NULL;}
static bool pmm_free_page(uint64_t p){(void)p;assert(0);return false;}
#ifdef SYLE_FIRMWARE_MANAGED
static int hv_enable(void){assert(stage==1&&fault_probe_address==(uintptr_t)root);enables++;stage=2;return enable_result;}
#endif
static __attribute__((noreturn)) void panic(const char *why){
 assert(enable_result&&stage==2&&!strcmp(why,"FIRMWARE HV ENABLE FAILED"));
 longjmp(finished,2);
}
static __attribute__((noreturn)) void ring3_enter(uint64_t entry,uint64_t sp,uint64_t which,uint64_t probe){
#ifdef SYLE_FIRMWARE_MANAGED
 assert(stage==2&&enables==1);
#else
 assert(stage==1&&!enables);
#endif
 assert(entry==USER_BASE&&sp==USER_BASE+4*PAGE-16&&which==0&&probe==(uintptr_t)root);
 entries++;longjmp(finished,1);
}
#include "runtime.inc"
int main(void){
 int result=setjmp(finished);if(!result)runtime();
 assert(result==1&&entries==1);
#ifdef SYLE_FIRMWARE_MANAGED
 stage=enables=entries=0;enable_result=1;
 result=setjmp(finished);if(!result)runtime();
 assert(result==2&&enables==1&&!entries);
#endif
 puts("management runtime: enable after exception setup, before user entry; failure prevents entry PASS");
}
