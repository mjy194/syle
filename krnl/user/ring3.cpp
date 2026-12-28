#include "ring3.hpp"
#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/diag.hpp"
#include "../../include/krnl/user.hpp"
#include "../../include/syle/guest_control.h"
#include "../paging/paging.h"
#include "../mem/memory.h"
#include "../boot/user_elf.h"
#include "../arch/x86_64/exceptions.h"
#ifdef SYLE_KERNEL_DEBUG
#include "../io/kernel_debugger.h"
#endif

/* Bounded bootstrap process. Inherit kernel-owned supervisor mappings;
 * user pages live in a separate PML4 slot. Storage belongs to krnl. */
#define PAGE 4096u
#define USER_BASE UINT64_C(0x8000000000)
#define NX (UINT64_C(1)<<63)
static uint64_t root[512] __attribute__((aligned(PAGE)));
static uint64_t user_pdpt[512] __attribute__((aligned(PAGE)));
static uint64_t user_pd[512] __attribute__((aligned(PAGE)));
static uint64_t user_pt[512] __attribute__((aligned(PAGE)));
static unsigned char code[PAGE] __attribute__((aligned(PAGE)));
static unsigned char data[PAGE] __attribute__((aligned(PAGE)));
static unsigned char stack[PAGE] __attribute__((aligned(PAGE)));
static unsigned char kernel_stack[32768] __attribute__((aligned(16)));
static unsigned char syscall_stack[32768] __attribute__((aligned(16)));
#ifdef RING3_CASE
#define SYLE_RING3_DIAGNOSTIC
extern unsigned char mgmt_image_start[], mgmt_image_end[];
#endif
static uint64_t user_entry = USER_BASE;
extern "C" {
extern void ring3_syscall_entry(void);
extern __attribute__((noreturn)) void ring3_kernel_switch(uint64_t, uint64_t, void (*)(void));
extern __attribute__((noreturn)) void ring3_enter(uint64_t, uint64_t, uint64_t, uint64_t);
extern bool krnl_cpu_start_smp(const struct syle_boot_info *, const char **);
}
#ifndef RING3_CASE
#define RING3_CASE 0
#endif
static constinit krnl::user::control_hooks g_control_hooks{};

namespace krnl::user {
    void set_control_hooks(const control_hooks &hooks) noexcept {
        g_control_hooks = hooks;
    }
}  // namespace krnl::user

static void guest_owner_exit(void) {
    if (g_control_hooks.on_exit && g_control_hooks.on_exit())
        panic("GUEST CLEANUP QUARANTINED");
}
static unsigned syscall_count;
#ifdef SYLE_FIRMWARE_MANAGED
static uint32_t runtime_info;
#endif
static uint64_t fault_probe_address;

#ifdef SYLE_RING3_DIAGNOSTIC
static __attribute__((noreturn)) void finish(int pass) {
    log_text(pass ? "RING3.PASS\n" : "RING3.FAIL\n");
    __asm__ volatile("outl %0,%1" :: "a"(pass ? 0x10u : 0x11u), "Nd"((uint16_t)0xf4));
    for (;;) __asm__ volatile("cli; hlt");
}
#endif
/* Only these complete user ranges are readable; subtraction avoids overflow.
 * No user mappings may change while a copy is in progress in this single CPU
 * prototype. Strings are copied/printed as bounded bytes, never kernel strings.
 */
static int readable(uint64_t p, uint64_t n) {
    if (n > 256) return 0;
    if (p >= USER_BASE && p < USER_BASE + 2*PAGE)
        return n <= USER_BASE + 2*PAGE - p;
    if (p >= USER_BASE + 3*PAGE && p < USER_BASE + 4*PAGE)
        return n <= USER_BASE + 4*PAGE - p;
    return 0;
}
extern "C" void ring3_syscall(struct frame *f) {
    if (f->cs != 0x2b || f->ss != 0x33 || (f->rflags & 0x3000))
        panic("BAD USER SYSCALL FRAME");
    ++syscall_count;
    switch (f->rax) {
    case SYLE_GUEST_CREATE: case SYLE_GUEST_START: case SYLE_GUEST_STOP:
    case SYLE_GUEST_STATUS: case SYLE_GUEST_DESTROY: case SYLE_GUEST_REAP:
    case SYLE_GUEST_STEP: case SYLE_GUEST_CONSOLE_SEND: case SYLE_GUEST_CONSOLE_RECV:
    case SYLE_GUEST_CONSOLE_SPACE:
    case SYLE_GUEST_CREATE_SECONDARY: case SYLE_GUEST_REAP_SECONDARY: case SYLE_GUEST_ROUND:
    case SYLE_GUEST_CREATE_TERTIARY: case SYLE_GUEST_REAP_TERTIARY: case SYLE_GUEST_ROUND_POOL:
    case SYLE_GUEST_CREATE_SLOT: case SYLE_GUEST_REAP_SLOT:
        f->rax = g_control_hooks.call
                     ? (uint64_t)g_control_hooks.call(f->rax, f->rdi, f->rsi)
                     : (uint64_t)-SYLE_GUEST_EPERM;
        break;
#ifdef SYLE_FIRMWARE_MANAGED
    case SYLE_GUEST_RUNTIME_INFO:
        f->rax = (f->rdi || f->rsi) ? (uint64_t)-SYLE_GUEST_EINVAL : runtime_info;
        break;
#endif
#ifdef SYLE_HOST_UART_INPUT
    case 4u: {
        constexpr int kConsoleEmpty = -1;
        constexpr int kConsoleUnavailable = -2;
        constexpr int kConsoleInvalid = -4;
        f->rax=(uint64_t)(int64_t)((f->rdi||f->rsi)?kConsoleInvalid:krnl::diag::log::uart_getc());
        if(g_control_hooks.fallback_console_recv&&
           ((int64_t)f->rax==kConsoleEmpty||(int64_t)f->rax==kConsoleUnavailable))
            f->rax=(uint64_t)(int64_t)g_control_hooks.fallback_console_recv();
        break;
    }
#endif
    case 1:
        if (!readable(f->rdi, f->rsi)) { f->rax = UINT64_MAX; break; }
        for (uint64_t i = 0; i < f->rsi; ++i) {
            char s[2] = {((const char *)(uintptr_t)f->rdi)[i], 0};
            log_text(s);
        }
        f->rax = f->rsi;
        break;
    case 2: f->rax = 1; break; /* one online bootstrap CPU; no VM claims */
    case 3:
        guest_owner_exit();
        log_text("RING3.EXIT syscall_count="); log_hex(syscall_count);
#ifdef SYLE_RING3_DIAGNOSTIC
        finish(RING3_CASE == 0 && f->rdi == 0 && syscall_count == 4);
#else
        log_text("MGMT.EXIT status="); log_hex(f->rdi);
        log_text("KRNL.IDLE\n");
#ifdef SYLE_FIRMWARE_MANAGED
        __asm__ volatile("outl %0,%1"::"a"(f->rdi?0x11u:0x10u),"Nd"((uint16_t)0xf4));
#endif
        for (;;) __asm__ volatile("cli; hlt");
#endif
    default: f->rax = UINT64_MAX; break;
    }
}
/* Shared exception hook. Diagnostics assert CPU isolation; the normal
 * bootstrap currently halts on a user fault instead of recovering a process. */
extern "C" void ring3_fault(const struct frame *f, uint64_t cr2) {
    if (f->vector == 2 || (f->cs & 3) != 3) return;
    guest_owner_exit();
    log_text("RING3.USER_FAULT vector="); log_hex(f->vector);
    log_text("RING3.USER_FAULT error="); log_hex(f->error);
    (void)cr2;
#ifdef SYLE_RING3_DIAGNOSTIC
    int pass = 0;
    if (RING3_CASE == 1) pass = f->vector == 14 && f->error == 5 && cr2 == fault_probe_address;
    if (RING3_CASE == 2) pass = f->vector == 14 && f->error == 7 && cr2 == USER_BASE;
    if (RING3_CASE == 3) pass = f->vector == 14 && f->error == 21 && cr2 == USER_BASE+4*PAGE-24;
    if (RING3_CASE == 4) pass = f->vector == 13 && f->error == 0;
    finish(pass);
#else
    panic("MANAGEMENT PROCESS FAULT");
#endif
}
static __attribute__((noreturn)) void runtime(void) {
#if defined(WX_ALIAS_TEST) && WX_ALIAS_TEST != 3
    /* Code copy above has populated the old writable identity translation.
     * The RX user alias now exists in the active root. Both addresses must
     * reject a supervisor write, proving seal + TLB revocation in hardware. */
    uint64_t alias = WX_ALIAS_TEST == 1 ? (uintptr_t)code : USER_BASE;
    log_text("WX.ALIAS_WRITE_TEST address="); log_hex(alias);
    *(volatile unsigned char *)(uintptr_t)alias = 0x90;
    panic("WX ALIAS WRITE WAS ALLOWED");
#endif
#ifdef SYLE_KERNEL_DEBUG
    kernel_debug_register_stacks(kernel_stack, sizeof kernel_stack, syscall_stack, sizeof syscall_stack);
#endif
    exceptions_user_setup((uintptr_t)(syscall_stack + sizeof syscall_stack), ring3_syscall_entry);
    log_text("RING3.OWN_CR3_AND_STACK\nRING3.USER_RX_DATA_RW_NX\n");
    fault_probe_address=(uintptr_t)root;
    uint64_t high = pmm_alloc_page_above(UINT64_C(0x100000000));
    if (high) {
        volatile uint64_t *v=reinterpret_cast<volatile uint64_t *>(krnl::mem::view(krnl::mem::hpa{high}).get());
        *v=UINT64_C(0x1234fedcba987650);
        if (*v!=UINT64_C(0x1234fedcba987650)) panic("RING3 HIGH MAP LOST");
        *v=0;
        if (!krnl::mem::free(krnl::mem::hpa{high})) panic("RING3 HIGH FREE FAILED");
        log_text("RING3.HIGH_SUPERVISOR_MAPPING_PASS\n");
        if (RING3_CASE==1) {
            fault_probe_address=(uintptr_t)v;
            log_text("RING3.HIGH_USER_DENIAL_TEST\n");
        }
    }
#ifdef SYLE_FIRMWARE_MANAGED
    /* Registration happened in kernel startup. Enable only after host APs,
     * the management address space/stack and user exception entry are ready.
     * Resource callbacks may now acquire pinned CPU sessions before CREATE. */
    if (!g_control_hooks.enable || g_control_hooks.enable() != 0) panic("FIRMWARE HV ENABLE FAILED");
#endif
    /* Assembly-only entry, no synthetic return address. */
    ring3_enter(user_entry, USER_BASE+4*PAGE-16, RING3_CASE, fault_probe_address);
}
extern "C" __attribute__((noreturn)) void ring3_start(const struct syle_boot_info *boot) {
    if (!boot || boot->image.base >= UINT64_C(0x100000000) ||
        boot->image.size > UINT64_C(0x100000000)-boot->image.base)
        panic("RING3 BOOTSTRAP REQUIRES IMAGE BELOW 4G");
    uint32_t a,b,c,d;
    __asm__ volatile("cpuid" : "=a"(a),"=b"(b),"=c"(c),"=d"(d) : "a"(0x80000000u));
    if (a < 0x80000001u) panic("RING3 NX REQUIRED");
    __asm__ volatile("cpuid" : "=a"(a),"=b"(b),"=c"(c),"=d"(d) : "a"(0x80000001u));
    if (!(d & (1u<<20))) panic("RING3 NX REQUIRED");
    __asm__ volatile("rdmsr" : "=a"(a),"=d"(d) : "c"(0xc0000080u));
    a = (a | (1u<<11)) & ~1u; /* NXE on; unsupported SYSCALL disabled */
    __asm__ volatile("wrmsr" :: "a"(a),"d"(d),"c"(0xc0000080u));
    __asm__ volatile("wrmsr" :: "a"(0u),"d"(0u),"c"(0x174u)); /* SYSENTER_CS */
    uintptr_t size;
#ifdef SYLE_RING3_DIAGNOSTIC
    size = (uintptr_t)mgmt_image_end - (uintptr_t)mgmt_image_start;
    if (!size || size > PAGE) panic("INVALID MANAGEMENT FLAT IMAGE");
    for (uintptr_t i=0; i<size; ++i) code[i]=mgmt_image_start[i];
#elif defined(SYLE_FIRMWARE_MANAGED)
    /* Kernel-selected immutable management ELF, separate from the disk payload. */
    extern const unsigned char firmware_mgmt_start[],firmware_mgmt_end[];
    size=(uintptr_t)firmware_mgmt_end-(uintptr_t)firmware_mgmt_start;
    if(!user_elf_load(firmware_mgmt_start,size,code,data,&user_entry))
        panic("INVALID FIRMWARE MANAGEMENT ELF");
#else
    if (!boot->user_image.base || !boot->user_image.size ||
        boot->user_image_buffer.base != boot->user_image.base ||
        boot->user_image.size > boot->user_image_buffer.size ||
        boot->user_image.base >= UINT64_C(0x100000000) ||
        boot->user_image.size > UINT64_C(0x100000000)-boot->user_image.base)
        panic("INVALID MANAGEMENT ELF BUFFER");
    size = boot->user_image.size;
    if (!user_elf_load((const void *)(uintptr_t)boot->user_image.base,
                      size, code, data, &user_entry))
        panic("INVALID MANAGEMENT ELF");
#endif
    /* Finish loading before removing ALL supervisor writable aliases. The
     * full BSP TLB flush completes before publishing the user RX mapping. */
    if (!krnl::mem::pgt::seal_code(krnl::mem::hpa{(uintptr_t)code}))
        panic("USER CODE ALIAS SEAL FAILED");
    log_text("RING3.ALL_CODE_ALIASES_RO\n");
#if defined(WX_ALIAS_TEST) && WX_ALIAS_TEST == 3
    /* No subsequent root switch: isolate the seal's own TLB invalidation. */
    log_text("WX.ALIAS_WRITE_TEST address="); log_hex((uintptr_t)code);
    *(volatile unsigned char *)code = 0x90;
    panic("WX ALIAS WRITE WAS ALLOWED");
#endif
#ifdef SYLE_FIRMWARE_MANAGED
    runtime_info = boot->runtime.menu | (boot->runtime.slots << 8);
    const char *smp_err = "HOST PARALLEL START FAILED";
    if (!krnl_cpu_start_smp(boot, &smp_err)) panic(smp_err);
#endif
    /* Inherit supervisor mappings, including the high MMIO window for GOP. */
    auto *kernel_root = reinterpret_cast<const uint64_t *>(krnl::mem::view(krnl::mem::hpa{krnl::mem::pgt::root()}).get());
    root[0] = kernel_root[0];
    for (unsigned i=256;i<512;++i)
        root[i] = kernel_root[i];
    root[1] = (uintptr_t)user_pdpt | 7;
    user_pdpt[0] = (uintptr_t)user_pd | 7;
    user_pd[0] = (uintptr_t)user_pt | 7;
    user_pt[0] = (uintptr_t)code | 5;       /* user RX */
    user_pt[1] = (uintptr_t)data | 7 | NX; /* user RW, non-executable */
    user_pt[3] = (uintptr_t)stack | 7 | NX;/* page 2 is an unmapped guard */
    uint64_t cr4;
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    if (cr4 & ((1u<<12) | (1u<<21)))
        panic("RING3 BOOTSTRAP DOES NOT SUPPORT LA57/SMAP");
    /* Flush inherited global translations too; this root does not use PGE. */
    cr4 &= ~(1u<<7);
    __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    uint64_t cr0;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    cr0 |= 1u<<16; /* supervisor write-protect */
    __asm__ volatile("mov %0,%%cr0" :: "r"(cr0) : "memory");
#ifdef SYLE_RING3_DIAGNOSTIC
    log_text("RING3.FLAT_IMAGE_LOADED bytes=");
#else
    log_text("MGMT.ELF_LOADED bytes=");
#endif
    log_hex(size);
    ring3_kernel_switch((uintptr_t)root, (uintptr_t)(kernel_stack+sizeof kernel_stack), runtime);
}
