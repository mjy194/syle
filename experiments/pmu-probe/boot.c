/* Standalone x86-64 UEFI diagnostic, run on the BSP before starting an OS. */
#include <efi.h>
#include <efilib.h>

struct idtr {
    UINT16 limit;
    UINT64 base;
} __attribute__((packed));

struct gate {
    UINT16 low, cs;
    UINT8 ist, type;
    UINT16 mid;
    UINT32 high, reserved;
} __attribute__((packed));

static struct gate idt[256] __attribute__((aligned(16)));
extern void probe_gp(void);
extern UINT64 probe_read(UINT32 msr, UINT64 *value);
extern UINT64 probe_write(UINT32 msr, UINT64 value);

/* Each probe returns 0 on success or 1 on #GP. Only the two labelled
 * instructions are recoverable. Nothing in this handler edits MSR state. */
__asm__(
".text\n"
"probe_read: mov %edi,%ecx\n"
"1: rdmsr\n"
"shl $32,%rdx\n"
"or %rax,%rdx\n"
"mov %rdx,(%rsi)\n"
"xor %eax,%eax\n"
"ret\n"
"probe_write: mov %edi,%ecx\n"
"mov %rsi,%rax\n"
"mov %rsi,%rdx\n"
"shr $32,%rdx\n"
"2: wrmsr\n"
"xor %eax,%eax\n"
"ret\n"
"probe_gp: mov 8(%rsp),%rax\n"
"lea 1b(%rip),%rdx\n"
"cmp %rax,%rdx\n"
"je 3f\n"
"lea 2b(%rip),%rdx\n"
"cmp %rax,%rdx\n"
"jne 5f\n"
"3: lea 4f(%rip),%rax\n"
"mov %rax,8(%rsp)\n"
"add $8,%rsp\n"
"iretq\n"
"4: mov $1,%eax\n"
"ret\n"
"5: ud2\n");

/* Run only on an idle counter. A frozen pair of samples must agree. */
static BOOLEAN count_instructions(UINT64 control,UINT64 *count){
    UINT64 selector=0,start=0,again=0;
    if(probe_read(0x186,&selector)||selector||probe_read(0xc1,&start)||start)return FALSE;
    if(probe_write(0x38f,control&~1ULL))return FALSE;
    BOOLEAN ok=!probe_write(0x186,0x4300c0)&&!probe_write(0x38f,control|1);
    if(ok){
        __asm__ volatile("mov $2000,%%ecx; 1: dec %%ecx; jnz 1b":::"rcx","cc","memory");
        ok=!probe_write(0x38f,control&~1ULL)&&!probe_read(0xc1,count)&&!probe_read(0xc1,&again);
    }
    UINT64 restore=probe_write(0x186,selector);
    restore|=probe_write(0xc1,start);
    restore|=probe_write(0x38f,control);
    return ok&&!restore&&*count>=4000&&*count==again;
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *system) {
    struct idtr original, temporary;
    UINT32 eax, ebx, ecx, edx;
    UINT64 flags, control=0, basic=0, entry=0, exit=0;
    UINT16 cs;
    InitializeLib(image,system);
    __asm__ volatile("cpuid" : "=a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx) : "0"(0x0a),"2"(0));
    Print(L"PMU CPUID.0A EAX=%08x EBX=%08x ECX=%08x EDX=%08x\r\n",eax,ebx,ecx,edx);
    __asm__ volatile("sidt %0":"=m"(original));
    if (original.limit >= sizeof(idt) || original.limit < 14*sizeof(struct gate)-1)
        return EFI_UNSUPPORTED;
    CopyMem(idt,(void *)(UINTN)original.base,original.limit+1);
    __asm__ volatile("mov %%cs,%0":"=r"(cs));
    UINT64 handler=(UINTN)probe_gp;
    idt[13]=(struct gate){handler,cs,0,0x8e,handler>>16,handler>>32,0};
    temporary=(struct idtr){original.limit,(UINTN)idt};
    __asm__ volatile("pushfq; pop %0; cli; lidt %1":"=r"(flags):"m"(temporary):"memory");
    UINT64 read_gp=probe_read(0x38f,&control);
    UINT64 write_gp=probe_write(0x38f,control);
    BOOLEAN shadow=!eax&&!read_gp&&!write_gp;
    UINT64 changed=control^1, readback=0, after_fault=0;
    BOOLEAN roundtrip=FALSE;
    if(shadow){
        roundtrip=!probe_write(0x38f,changed)&&!probe_read(0x38f,&readback)&&readback==changed&&
                  probe_write(0x38f,1ULL<<63)==1&&!probe_read(0x38f,&after_fault)&&after_fault==changed;
        if(probe_write(0x38f,control))roundtrip=FALSE;
    }
    UINT64 basic_gp=probe_read(0x480,&basic);
    UINT32 true_controls=(basic>>55)&1;
    UINT64 entry_gp=probe_read(true_controls?0x490:0x484,&entry);
    UINT64 exit_gp=probe_read(true_controls?0x48f:0x483,&exit);
    UINT64 retired=0;
    BOOLEAN counting=(eax&255)>=2&&((eax>>8)&255)>0&&!(ebx&2)&&!read_gp&&!write_gp;
    BOOLEAN passed=counting&&count_instructions(control,&retired);
    __asm__ volatile("lidt %0; push %1; popfq"::"m"(original),"r"(flags):"memory","cc");
    Print(L"PMU GLOBAL_CTRL read_gp=%d write_gp=%d value=%lx\r\n",read_gp,write_gp,control);
    Print(L"PMU VMX basic_gp=%d true=%d entry_gp=%d exit_gp=%d entry=%lx exit=%lx\r\n",
          basic_gp,true_controls,entry_gp,exit_gp,entry,exit);
    if(shadow)Print(L"PMU GLOBAL_CTRL software_roundtrip=%s readback=%lx after_reserved_write=%lx\r\n",roundtrip?L"PASS":L"FAIL",readback,after_fault);
    if(counting)Print(L"PMU retired=%ld frozen_count_test=%s\r\n",retired,passed?L"PASS":L"FAIL");
    Print(L"PMU DONE\r\n");
    return EFI_SUCCESS;
}
