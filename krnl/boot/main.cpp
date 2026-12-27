#include "../../hvpp/mach/umach.hpp"
#include <hv/hv.hpp>
#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/page.hpp"

extern "C" {
#include <stdbool.h>
#include "../../include/syle/boot.h"
#include "../../include/syle/boot_validate.h"
#include "../../include/syle/hv.h"
#include "../arch/x86_64/exceptions.h"

#include "../user/ring3.hpp"
#include "../mem/memory.h"
#include "../paging/paging.h"
#include "../devices/platform_policy.h"
#ifdef SMP_TEST
#include "../tests/smp.h"
#endif

#ifdef SIMPLE_GUEST_PROTOTYPE
// The retired experiment supplies these two entry points when linked.
bool simple_guest_bind(const void *, size_t);
bool simple_guest_succeeded(void);
#endif
void firmware_early_storage(void);
bool firmware_disk_bind(const void*,size_t);
bool firmware_display_bind(const struct syle_framebuffer*);
void log_output_mode(unsigned);
bool firmware_probe_run(void);
bool linux_recovery_pf_probe(void);
bool linux_recovery_cr_probe(void);
bool linux_recovery_first_exit(void);
bool cache_registered_platform_type(const struct syle_boot_info *,uint8_t);
bool cache_registered_platform(const struct syle_boot_info *);
void cache_uc_probe(const struct syle_boot_info *);
extern char __rodata_start[];
}

static uint64_t krnl_acpi_rsdp_addr;
extern "C" uint64_t krnl_boot_acpi_rsdp(void) { return krnl_acpi_rsdp_addr; }

#ifdef SYLE_FIRMWARE_MANAGED
#include "second_disk.inc"
#endif

#ifdef SYLE_EARLY_STORAGE_LOG
extern "C" {
#include "firmware_crash_log.inc"
}
#endif

/* First kernel entry, loaded from its own ELF image. No firmware calls. */
extern "C" [[noreturn]] void syle_main(const struct syle_boot_info *boot) {
    __asm__ volatile ("cli" ::: "memory");
    if (!syle_boot_info_valid(boot))
        panic("INVALID BOOT INFO");
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode && (boot->size != sizeof(*boot) || !syle_runtime_profile_admitted(&boot->runtime) ||
                        boot->host_cpus != boot->runtime.hosts))
        panic("INVALID RUNTIME PROFILE");
#endif
    krnl_acpi_rsdp_addr = boot->acpi_rsdp;
    log_text("SYLE.KRNL_ENTRY\nBOOT_INFO.V4\n");
    log_text("BOOT.MAP_BYTES="); log_hex(boot->memory_map_bytes);
    log_text("BOOT.IMAGE_BASE="); log_hex(boot->image.base);
    log_text("BOOT.KERNEL_BASE="); log_hex(boot->kernel_image.base);
    log_text("BOOT.ACPI_RSDP="); log_hex(boot->acpi_rsdp);
    log_text("BOOT.NO_RECLAIM (firmware reservations retained)\n");
    log_text("STAGE0.POST_EBS\n");
    log_text("IDT+IST READY\n");
    if (!krnl::mem::ref().init(*boot)) panic("INVALID PHYSICAL MEMORY MAP");
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode && !second_reserved(*boot)) panic("INVALID RUNTIME PROFILE OR DISK RESERVATION");
#endif
    log_text("KRNL.PMM_READY\n");
    auto probe = krnl::mem::ref().alloc();
    if (!probe || !krnl::mem::ref().release(probe))
        panic("PMM ALLOC/FREE SELFTEST FAILED");
    if (krnl::mem::ref().release(probe)) panic("PMM DOUBLE FREE SELFTEST FAILED");
    if (!krnl::page::ref().init(*boot)) panic("PAGING INIT FAILED");
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode && boot->runtime.slots > 1) {
        second.seed = reinterpret_cast<const uint8_t *>(krnl::mem::ref().view(boot->second_disk.base).get());
        second.overlay = reinterpret_cast<uint8_t *>(krnl::mem::ref().view(boot->second_disk_overlay.base).get());
        if (!second.seed || !second.overlay) panic("SECOND DISK MAPPING FAILED");
        log_text("KRNL.SECOND_DISK_RESERVED base="); log_hex(boot->second_disk.base);
        if (boot->runtime.slots == 3) {
            third.seed = second.seed;
            third.overlay = reinterpret_cast<uint8_t *>(krnl::mem::ref().view(boot->third_disk_overlay.base).get());
            if (!third.overlay) panic("THIRD DISK MAPPING FAILED");
            log_text("KRNL.THIRD_DISK_OVERLAY base="); log_hex(boot->third_disk_overlay.base);
        }
    }
#endif
#ifdef SYLE_EARLY_STORAGE_LOG
    crash_boot=boot;
#endif
    if (SYLE_PLATFORM_BLOCK_TRANSPORT != HOST_BLOCK_NONE)
        firmware_early_storage();
#ifdef SYLE_FIRMWARE_PROBE
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode) {
#endif
#ifdef SYLE_FIRMWARE_DISK
    if(!firmware_disk_bind(krnl::mem::ref().view(krnl::mem::hpa{boot->user_image.base}).get(),(size_t)boot->user_image.size))panic("INVALID FIRMWARE DISK");
#endif
#ifdef SYLE_FIRMWARE_MANAGED
#ifdef SYLE_FIRMWARE_GRAPHICS
    struct syle_framebuffer mapped_fb = boot->framebuffer;
    if (mapped_fb.valid && krnl::page::ref().framebuffer())
        mapped_fb.base = reinterpret_cast<uint64_t>(krnl::page::ref().framebuffer().get());
    if(!firmware_display_bind(&mapped_fb))panic("GUEST DISPLAY TARGET UNAVAILABLE");
    log_text("DISPLAY.GOP width=");log_hex(mapped_fb.width);
    log_text(" height=");log_hex(mapped_fb.height);
    log_text(" stride=");log_hex(mapped_fb.stride);
    if (boot->uart_present) log_output_mode(1);
#endif
    if(!syle::mach::install(boot->runtime))panic("FIRMWARE MANAGEMENT BACKEND UNAVAILABLE");
    ring3_start(boot);
    }
#else
    bool firmware_ok = firmware_probe_run();
    __asm__ volatile("outl %0,%1" : : "a"(firmware_ok ? 0x10u : 0x11u), "Nd"((uint16_t)0xf4));
    for (;;) __asm__ volatile("cli; hlt");
#endif
#endif
#if defined(LINUX_FIRST_EXIT_RECOVERY) || defined(LINUX_CR_RECOVERY) || defined(LINUX_PF_RECOVERY)
#if defined(LINUX_PF_RECOVERY)
    bool observed = linux_recovery_pf_probe();
#elif defined(LINUX_CR_RECOVERY)
    bool observed = linux_recovery_cr_probe();
#else
    bool observed = linux_recovery_first_exit();
#endif
    __asm__ volatile("outl %0,%1" : : "a"(observed ? 0x10u : 0x11u), "Nd"((uint16_t)0xf4));
    for (;;) __asm__ volatile("cli; hlt");
#endif
#ifdef SIMPLE_GUEST_PROTOTYPE
    /* The loader-owned file stays reserved by the existing V4 payload ranges.
     * A separate opt-in target is the only consumer of this provisional ABI. */
    if (boot->user_image.size > SYLE_BOOT_SIMPLE_GUEST_MAX_BYTES ||
        !simple_guest_bind(krnl::mem::ref().view(krnl::mem::hpa{boot->user_image.base}).get(),
                           (size_t)boot->user_image.size)) {
        log_text("SIMPLE_GUEST.IMAGE_REJECTED no_vmx_attempt\n");
    } else {
        syle::hv::probe_platform();
    }
    bool completed = simple_guest_succeeded();
    log_text(completed ? "SIMPLE_GUEST.PROTOTYPE_PASS\n" :
                         "SIMPLE_GUEST.NOT_COMPLETED\n");
    /* This image is a QEMU-targeted prototype, never the default boot image.
     * Missing VMX and all rejected/failed paths use failure status, not smoke. */
    __asm__ volatile ("outl %0,%1" : : "a"(completed ? 0x10u : 0x11u),
                      "Nd"((uint16_t)0xf4));
    for (;;) __asm__ volatile("cli; hlt");
#endif
#ifdef NESTED_WT_PLATFORM_TEST
    if(cache_registered_platform_type(boot,4))syle::hv::probe_platform();
    else log_text("NESTED.WT_PLATFORM_BLOCKED no_transition\n");
#elif defined(NESTED_UC_PLATFORM_TEST)
    if(cache_registered_platform(boot))syle::hv::probe_platform();
    else log_text("NESTED.UC_PLATFORM_BLOCKED no_transition\n");
#elif defined(CACHE_UC_TEST)
    cache_uc_probe(boot);
#elif defined(SMP_TEST)
    smp_probe(boot);
#else
    syle::hv::probe_platform();
#endif
    /* Verify that high frames are actually writable through the new mapping,
     * not merely counted by the allocator. No requirement on small machines. */
    auto high_page=krnl::mem::ref().alloc(krnl::mem::zone{UINT64_C(0x100000000), 0});
    uint64_t high=high_page ? high_page.physical.value : 0u;
    if (high) {
        auto *v=reinterpret_cast<volatile uint64_t *>(high_page.view.get());
        for (unsigned i=0;i<512;++i) v[i]=high^i^UINT64_C(0x5a6bd38ef091c247);
        for (unsigned i=0;i<512;++i)
            if (v[i]!=(high^i^UINT64_C(0x5a6bd38ef091c247))) panic("HIGH RAM SELFTEST FAILED");
        for (unsigned i=0;i<512;++i) v[i]=0;
        if (!krnl::mem::ref().release(high_page)) panic("HIGH RAM FREE FAILED");
        log_text("PMM.HIGH_WRITE_READ_FREE_PASS physical=");log_hex(high);
    } else log_text("PMM.NO_FREE_HIGH_RAM\n");
    const auto stats = krnl::mem::ref().get_stats();
    log_text("PMM.ADDRESS_LIMIT=");log_hex(stats.limit);
    log_text("PMM.FREE_PAGES="); log_hex(stats.free);
    log_text("PMM.ALLOCATED_PAGES="); log_hex(stats.allocated);
#ifdef MEMORY_CASE
    log_text("MEMORY.PROTECTION_TEST\n");
#if MEMORY_CASE == 1
    *(volatile unsigned char *)(uintptr_t)syle_main = 0x90;
#elif MEMORY_CASE == 2
    unsigned char instructions[16] = {0xc3};
    ((void (*)(void))(uintptr_t)instructions)();
#elif MEMORY_CASE == 3
    uint64_t zero = 0;
    __asm__ volatile("mov (%0),%%rax"::"r"(zero):"rax","memory");
#elif MEMORY_CASE == 4
    *(volatile unsigned char *)__rodata_start = 0x90;
#elif MEMORY_CASE == 5
    static unsigned char nx_data[4096] __attribute__((aligned(4096))) = {0xc3};
    ((void (*)(void))(uintptr_t)nx_data)();
#endif
    panic("MEMORY PROTECTION FAILED");
#endif
#ifdef RING3_TEST
    ring3_start(boot);
#endif
#ifdef FAULT_TEST
#if FAULT_TEST == 6
    __asm__ volatile("ud2");
#elif FAULT_TEST == 14
    *(volatile uint64_t *)0xffff800000000000ULL = 0x1234;
#else
    panic("EXPLICIT PANIC TEST");
#endif
#endif
#ifdef SMOKE_TEST
    log_text("STAGE0.SMOKE_PASS\n");
    /* QEMU isa-debug-exit: (0x10 << 1) | 1 == 33. */
    __asm__ volatile ("outl %0,%1" : : "a"(0x10u), "Nd"((uint16_t)0xf4));
#endif
#if !defined(RING3_TEST) && !defined(FAULT_TEST) && !defined(SMOKE_TEST)
    if (boot->mode == 0) {
#ifdef SYLE_MANAGED_GUEST
        extern bool linux_guest_startup_install(void);
        if (!linux_guest_startup_install()) panic("MANAGED GUEST BACKEND UNAVAILABLE");
#endif
        ring3_start(boot);
    }
    log_text("KRNL.DIAGNOSTIC_IDLE\n");
#endif
    for (;;) __asm__ volatile ("hlt");
}
