#include "firmware_vm_fixture.h"
#include "../firmware_mmio_memory.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(a,0); VM_TEST_FIXTURE(b,0); static struct firmware_vm *selected;
static unsigned reads,fetches,fail_at;
static const uint32_t fields[]={0x6800,0x6802,0x6804,0x2806,0x6808,0x4816,0x0802};
static bool rd(uint32_t field,uint64_t *value){
 assert(reads<7&&field==fields[reads]);*value=++reads;return reads!=fail_at;
}
static void log_text(const char *s){(void)s;}
size_t fmm_fetch(const struct fmm_memory *m,uint64_t rip,uint8_t bytes[15]){
 assert(m->memory==selected->memory&&rip==0x1234);
 assert(m->cr0==1&&m->cr3==2&&m->cr4==3&&m->efer==4&&m->cs_base==5&&m->cs_ar==6&&m->cs_selector==7);
 fetches++;bytes[0]=selected==&a?0xec:0xee;return 1;
}
#include "../../hvpp/vm/vmem/instruction_fetch.h"
int main(void){
 for(unsigned vm=0;vm<2;vm++)for(unsigned failure=0;failure<=7;failure++){
  selected=vm?&b:&a;reads=fetches=0;fail_at=failure;uint8_t bytes[15]={0};
  const struct syle_instruction_fetch_ops ops={rd,fmm_fetch,log_text};
  size_t count=syle_instruction_fetch(selected->memory,0x1234,bytes,&ops);
  assert(count==(failure==0)&&fetches==(failure==0));
  assert(reads==(failure?failure:7));
  assert(bytes[0]==(failure?0:vm?0xee:0xec));
 }
 puts("Instruction fetch: selected VM memory and complete VMCS capture before fetch PASS");
}
