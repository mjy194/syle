#include "../../include/krnl/smp_cpu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static _Alignas(4096) unsigned char page[4096];
static unsigned char before[4096];
static uint64_t read_le(unsigned offset,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;i++)v|=(uint64_t)page[offset+i]<<(i*8);return v;}
int main(void) {
    void(*entry)(void*)=(void(*)(void*))(uintptr_t)0x4001000;
    assert(smp_bootstrap_prepare(page,0x8000,0x100000,0x4010000,entry,(void*)0x4020000));
    assert(read_le(0x200,4)==0x100000&&read_le(0x208,8)==0x4010000);
    assert(read_le(0x210,8)==0x4001000&&read_le(0x218,8)==0x4020000);
    assert(read_le(0x222,4)==0x8240);
    memcpy(before,page,4096);
#define BAD(phys,cr3,stack,ep) do{assert(!smp_bootstrap_prepare(page,phys,cr3,stack,ep,(void*)0x4020000));assert(!memcmp(before,page,4096));}while(0)
    BAD(0,0x100000,0x4010000,entry);BAD(0x100000,0x100000,0x4010000,entry);
    BAD(0x8001,0x100000,0x4010000,entry);BAD(0x8000,0x100000000ULL,0x4010000,entry);
    BAD(0x8000,0x100001,0x4010000,entry);BAD(0x8000,0x100000,0x800000000000ULL,entry);
    BAD(0x8000,0x100000,0x4010000,0);

    struct smp_cpu_boot aps[] = {
        {7, 0x4010000, (void *)0x4020000},
        {2, 0x4030000, (void *)0x4040000},
        {0x107, 0x4050000, (void *)0x4060000},
    };
    assert(smp_bootstrap_prepare_many(page,0x8000,0x100000,entry,aps,3));
    assert(read_le(0x204,4)==3);
    for(unsigned i=0;i<3;i++){
        const unsigned record=0x280+24*i;
        assert(read_le(record,4)==aps[i].apic_id);
        assert(read_le(record+8,8)==aps[i].stack_top);
        assert(read_le(record+16,8)==(uintptr_t)aps[i].context);
    }
    memcpy(before,page,sizeof before);
    aps[2].apic_id=7;
    assert(!smp_bootstrap_prepare_many(page,0x8000,0x100000,entry,aps,3));
    assert(!memcmp(before,page,sizeof before));
    aps[2].apic_id=19;
    aps[2].stack_top=aps[1].stack_top;
    assert(!smp_bootstrap_prepare_many(page,0x8000,0x100000,entry,aps,3));
    assert(!memcmp(before,page,sizeof before));
    puts("PASS SMP bootstrap layout and atomic input rejection");
}
