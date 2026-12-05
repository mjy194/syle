#include "../firmware_apic_transaction.h"
#include "../guest_mmio_mov.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct {struct {struct {struct {uint64_t page;} vmcs;} host;} bsp;} host_pool;
static uint8_t instruction[3];
static size_t available;
static unsigned validations, validated_width;
static bool memory_ok;
size_t fmm_fetch(const struct fmm_memory *m,uint64_t rip,uint8_t bytes[15]) {
    (void)m;assert(rip==0x1000);memcpy(bytes,instruction,available);return available;
}
static bool validate(unsigned width,uint64_t va,uint64_t gla,uint64_t gpa,uint64_t base) {
    validations++;validated_width=width;
    assert(va==gla&&gpa==base&&va==base);
    return memory_ok;
}
bool fmm_device_access(const struct fmm_memory *m,uint64_t va,unsigned width,bool write,
    uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base) {
    (void)m;(void)write;(void)q;assert(reason==48&&!vector);
    return validate(width,va,gla,gpa,base);
}
#include "../../hvpp/boot/hpet_runtime.h"
static size_t dm_fetch(void *c,uint64_t rip,uint8_t bytes[15]){return fmm_fetch((const struct fmm_memory*)c,rip,bytes);}
static bool dm_validate(void *c,uint64_t va,unsigned w,bool wr_op,uint32_t r,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vec,uint64_t base){
 return fmm_device_access((const struct fmm_memory*)c,va,w,wr_op,r,q,gla,gpa,vec,base);
}
static bool firmware_device_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov,uint64_t base,unsigned max_width){
 struct syle_device_mov_exit ex={e->rip,e->rsp,e->linear,e->physical,e->qualification,e->blocking,e->pending_debug,e->dr7,e->ds_base,e->es_base,e->ss_base,e->reason,e->entry_event,e->vectoring};
 struct syle_device_mov_io io={(void*)m,dm_fetch,dm_validate};
 return syle_device_mov_decode_and_validate(host_pool.bsp.host.vmcs.page!=0,&ex,g,mov,base,max_width,&io);
}
int main(void) {
    const uint64_t base=0xfed00000;
    struct fmm_memory memory={0};
    struct fat_exit exit={.rip=0x1000,.linear=base,.physical=base,.reason=48,.dr7=0x400};
    uint64_t gpr[15]={UINT64_C(0x1234567887654321),base},saved[15];
    memcpy(saved,gpr,sizeof saved);host_pool.bsp.host.vmcs.page=4096;
    for(unsigned write=0;write<2;write++)for(unsigned width=1;width<=8;width*=2) {
        available=0;
        if(width==8)instruction[available++]=0x48;
        if(width==2)instruction[available++]=0x66;
        instruction[available++]=write?(width==1?0x88:0x89):(width==1?0x8a:0x8b);
        instruction[available++]=3; /* [RBX], RAX */
        for(unsigned max=4;max<=8;max+=4) {
            struct guest_mmio_mov mov;
            validations=0;memory_ok=true;
            bool accepted=(width==4||width==8)&&width<=max;
            assert(firmware_device_mov(&memory,&exit,gpr,&mov,base,max)==accepted);
            assert(validations==(unsigned)accepted);
            if(accepted)assert(validated_width==width&&mov.width==width&&mov.write==write);
            assert(!memcmp(saved,gpr,sizeof saved));
            validations=0;exit.physical=base+1;
            assert(!firmware_device_mov(&memory,&exit,gpr,&mov,base,max)&&!validations);
            exit.physical=base;memory_ok=false;
            assert(!firmware_device_mov(&memory,&exit,gpr,&mov,base,max));
        }
    }
    puts("Device MOV: explicit 32/64-bit device widths, early rejection, alignment and memory failure PASS");
}
