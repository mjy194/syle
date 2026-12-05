/* One bounded, nonvolatile breadcrumb when the native disk cannot commit.
 * The next loader on this ESP copies the record before opening boot.log. */
static const struct syle_boot_info *crash_boot;
static struct {
    char magic[8];
    uint32_t length, sequence;
    char payload[2032];
} crash_record;
static char16_t crash_name[]=u"SyleLastFailure";
static uint8_t crash_guid[16] __attribute__((aligned(8)));
static uint8_t crash_stack[32768] asm("crash_stack") __attribute__((aligned(16),used));
static uint64_t crash_entry;

typedef uint64_t (__attribute__((ms_abi)) *efi_set_variable)(
    char16_t *, void *, uint32_t, uint64_t, void *);

static uint64_t crash_write_physical(void) asm("crash_write_physical");
__attribute__((used,noinline)) static uint64_t crash_write_physical(void){
    return ((efi_set_variable)(uintptr_t)crash_entry)(crash_name,crash_guid,7,
                                                       sizeof crash_record,&crash_record);
}

/* The kernel ELF and its static buffers were loaded at identity addresses
 * before EBS. Run the physical-mode service on a private identity stack in
 * the firmware's original mappings, restoring the caller's CR3 and flags. */
__attribute__((naked,noinline)) static uint64_t crash_call(uint64_t fw_cr3 __attribute__((unused))){
    __asm__ volatile(
        "pushfq; cli; push %rbx; push %r12; push %r13; push %r14;"
        "mov %rsp,%rbx; mov %cr3,%r12; mov %cr0,%r13; mov %cr4,%r14;"
        "mov %r13,%rax; and $-13,%rax; or $2,%rax; mov %rax,%cr0;"
        "mov %r14,%rax; or $0x200,%rax; mov %rax,%cr4;"
        "lea crash_stack+32768(%rip),%rsp; mov %rdi,%cr3;"
        "sub $528,%rsp; fxsave64 (%rsp); fninit;"
        "movl $0x1f80,512(%rsp); ldmxcsr 512(%rsp); cld;"
        "call crash_write_physical; fxrstor64 (%rsp); mov %r12,%cr3;"
        "mov %r14,%cr4; mov %r13,%cr0; mov %rbx,%rsp; pop %r14; pop %r13;"
        "pop %r12; pop %rbx; popfq; ret");
}

void firmware_save_crash_log(void){
    extern const char *krnl_log_buffer(size_t *);
    if(!crash_boot || crash_boot->size!=sizeof(*crash_boot) || !crash_boot->crash_set_variable)return;
    size_t n;
    const char *log=krnl_log_buffer(&n);
    if(n>sizeof crash_record.payload){log+=n-sizeof crash_record.payload;n=sizeof crash_record.payload;}
    __builtin_memcpy(crash_record.magic,"SYLELOG1",8);
    crash_record.sequence=1;
    crash_record.length=n;
    __builtin_memcpy(crash_record.payload,log,n);
    __builtin_memcpy(crash_guid,crash_boot->crash_esp_guid,sizeof crash_guid);
    crash_entry=crash_boot->crash_set_variable;
    uint64_t status=crash_call(crash_boot->inherited_cr3);
    log_text("EFI.CRASH_VARIABLE status=");log_hex(status);
}
