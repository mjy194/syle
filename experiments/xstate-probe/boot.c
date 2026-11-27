/* BSP firmware check of Syle's standard x87/SSE xstate profile. */
#include <efi.h>
#include <efilib.h>

static UINT8 original[576] __attribute__((aligned(64)));
static UINT8 sample[576] __attribute__((aligned(64)));

static UINT64 xget(void){
    UINT32 lo,hi;
    __asm__ volatile("xgetbv":"=a"(lo),"=d"(hi):"c"(0));
    return (UINT64)hi<<32|lo;
}
static void xset(UINT64 x){
    __asm__ volatile("xsetbv"::"a"((UINT32)x),"d"((UINT32)(x>>32)),"c"(0):"memory");
}
static void save(UINT8 *buf){
    __asm__ volatile("xsave64 (%0)"::"r"(buf),"a"(3),"d"(0):"memory");
}
static void restore(UINT8 *buf){
    __asm__ volatile("xrstor64 (%0)"::"r"(buf),"a"(3),"d"(0):"memory");
}
EFI_STATUS efi_main(EFI_HANDLE image,EFI_SYSTEM_TABLE *system){
    UINT32 a,b,c,d;
    InitializeLib(image,system);
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"0"(1),"2"(0));
    if(!(c&(1u<<26)))return EFI_UNSUPPORTED;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"0"(7),"2"(0));
    if(!(b&1))return EFI_UNSUPPORTED;
    UINT64 cr4,flags;
    __asm__ volatile("mov %%cr4,%0; pushfq; pop %1; cli":"=r"(cr4),"=r"(flags)::"memory");
    __asm__ volatile("mov %0,%%cr4"::"r"(cr4|0x50000):"memory");
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"0"(1),"2"(0));
    BOOLEAN ok=(c&(1u<<27))!=0;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"0"(13),"2"(0));
    ok=ok&&a==3&&b==576&&c==576&&!d;
    UINT64 saved_xcr=xget(),fs,v;
    xset(3);
    save(original);
    __asm__ volatile("rdfsbase %0":"=r"(fs));
    const UINT64 sentinel=0x123456789ULL;
    __asm__ volatile("wrfsbase %0; movq %0,%%xmm1"::"r"(sentinel):"memory");
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"0"(0),"2"(0));
    __asm__ volatile("rdfsbase %0; wrfsbase %1":"=&r"(v):"r"(fs):"memory");
    ok=ok&&v==sentinel&&xget()==3;
    save(sample);
    __asm__ volatile("pxor %%xmm1,%%xmm1":::"memory");
    restore(sample);
    __asm__ volatile("movq %%xmm1,%0":"=r"(v));
    ok=ok&&v==sentinel;
    restore(original);
    xset(saved_xcr);
    __asm__ volatile("mov %0,%%cr4; push %1; popfq"::"r"(cr4),"r"(flags):"cc","memory");
    Print(L"XSTATE %s FS base, XCR0 and XMM across VM exit\r\n",ok?L"PASS":L"FAIL");
    return ok?EFI_SUCCESS:EFI_DEVICE_ERROR;
}
