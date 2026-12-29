#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/dev.hpp"
#include "../../include/krnl/diag.hpp"

extern "C" {
#include <stdbool.h>
#include "../../include/syle/boot.h"
#include "../../include/syle/boot_validate.h"
#include "../arch/x86_64/exceptions.h"

#include "../user/ring3.hpp"
#include "../devices/platform_policy.h"
#ifdef SMP_TEST
#include "../tests/smp.h"
#endif

#ifdef SIMPLE_GUEST_PROTOTYPE
// The retired experiment supplies these two entry points when linked.
bool simple_guest_bind(const void *, size_t);
bool simple_guest_succeeded(void);
#endif
bool krnl_acpi_init(const struct syle_boot_info *);
bool syle_mach_install(const struct syle_runtime_profile *);
void syle_platform_probe(void);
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

#ifdef SYLE_FIRMWARE_MANAGED
#include "second_disk.inc"
#endif

#ifdef SYLE_EARLY_STORAGE_LOG
extern "C" void firmware_crash_log_bind(const struct syle_boot_info *boot);
#endif

#ifdef VMX_ROOT_TEST
extern "C" bool syle_vmx_probe_alloc_page(bool below_4g, uint64_t *pa_out, void **va_out) {
    const auto p = below_4g ? krnl::mem::alloc_below(krnl::mem::kLowDirectLimit) : krnl::mem::alloc();
    if (!p) return false;
    *pa_out = p.pa.val;
    *va_out = p.va.get();
    return true;
}
extern "C" bool syle_vmx_probe_free_page(uint64_t pa) {
    return krnl::mem::free(krnl::mem::hpa{pa});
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
    log_text("SYLE.KRNL_ENTRY\nBOOT_INFO.V4\n");
    log_text("BOOT.MAP_BYTES="); log_hex(boot->memory_map_bytes);
    log_text("BOOT.IMAGE_BASE="); log_hex(boot->image.base);
    log_text("BOOT.KERNEL_BASE="); log_hex(boot->kernel_image.base);
    log_text("BOOT.ACPI_RSDP="); log_hex(boot->acpi_rsdp);
    log_text("BOOT.NO_RECLAIM (firmware reservations retained)\n");
    log_text("STAGE0.POST_EBS\n");
    log_text("IDT+IST READY\n");
    if (!krnl::mem::init(boot)) panic("INVALID PHYSICAL MEMORY MAP");
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode && !second_reserved(*boot)) panic("INVALID RUNTIME PROFILE OR DISK RESERVATION");
#endif
    log_text("KRNL.PMM_READY\n");
    auto probe = krnl::mem::alloc();
    if (!probe || !krnl::mem::free(probe))
        panic("PMM ALLOC/FREE SELFTEST FAILED");
    if (krnl::mem::free(probe)) panic("PMM DOUBLE FREE SELFTEST FAILED");
    krnl::mem::pgt::init(boot);
#if !defined(RING3_TEST) && !defined(FAULT_TEST) && !defined(SMOKE_TEST) && !defined(SMP_TEST)
    {
        krnl::dev::fb::info fb_info{};
        if (boot->framebuffer.valid && boot->framebuffer.format <= 1u &&
            boot->framebuffer.width != 0u && boot->framebuffer.height != 0u &&
            boot->framebuffer.stride >= boot->framebuffer.width) {
            fb_info.va = krnl::mem::pgt::fb();
            fb_info.pa = boot->framebuffer.base;
            fb_info.size = boot->framebuffer.size;
            fb_info.width = boot->framebuffer.width;
            fb_info.height = boot->framebuffer.height;
            fb_info.stride = boot->framebuffer.stride;
            fb_info.format = (boot->framebuffer.format == 1u) ? krnl::dev::fb::fmt::bgrx8
                                                              : krnl::dev::fb::fmt::rgbx8;
            fb_info.valid = true;
        }
        krnl::dev::fb::register_info(fb_info);
    }
#endif
    (void)krnl_acpi_init(boot);
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode && boot->runtime.slots > 1) {
        second.seed = reinterpret_cast<const uint8_t *>(krnl::mem::view(boot->second_disk.base).get());
        second.overlay = reinterpret_cast<uint8_t *>(krnl::mem::view(boot->second_disk_overlay.base).get());
        if (!second.seed || !second.overlay) panic("SECOND DISK MAPPING FAILED");
        log_text("KRNL.SECOND_DISK_RESERVED base="); log_hex(boot->second_disk.base);
        if (boot->runtime.slots == 3) {
            third.seed = second.seed;
            third.overlay = reinterpret_cast<uint8_t *>(krnl::mem::view(boot->third_disk_overlay.base).get());
            if (!third.overlay) panic("THIRD DISK MAPPING FAILED");
            log_text("KRNL.THIRD_DISK_OVERLAY base="); log_hex(boot->third_disk_overlay.base);
        }
    }
#endif
#ifdef SYLE_EARLY_STORAGE_LOG
    firmware_crash_log_bind(boot);
#endif
    if (SYLE_PLATFORM_BLOCK_TRANSPORT != HOST_BLOCK_NONE)
        firmware_early_storage();
#ifdef SYLE_FIRMWARE_PROBE
#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode) {
#endif
#ifdef SYLE_FIRMWARE_DISK
    if(!firmware_disk_bind(krnl::mem::view(krnl::mem::hpa{boot->user_image.base}).get(),(size_t)boot->user_image.size))panic("INVALID FIRMWARE DISK");
#endif
#ifdef SYLE_FIRMWARE_MANAGED
#ifdef SYLE_FIRMWARE_GRAPHICS
    struct syle_framebuffer mapped_fb = boot->framebuffer;
    if (mapped_fb.valid && krnl::mem::pgt::fb())
        mapped_fb.base = reinterpret_cast<uint64_t>(krnl::mem::pgt::fb().get());
    if(!firmware_display_bind(&mapped_fb))panic("GUEST DISPLAY TARGET UNAVAILABLE");
    log_text("DISPLAY.GOP width=");log_hex(mapped_fb.width);
    log_text(" height=");log_hex(mapped_fb.height);
    log_text(" stride=");log_hex(mapped_fb.stride);
    if (boot->uart_present) krnl::diag::log::set_sink(krnl::diag::log::sink::chr);
#endif
    if(!syle_mach_install(&boot->runtime))panic("FIRMWARE MANAGEMENT BACKEND UNAVAILABLE");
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
        !simple_guest_bind(krnl::mem::view(krnl::mem::hpa{boot->user_image.base}).get(),
                           (size_t)boot->user_image.size)) {
        log_text("SIMPLE_GUEST.IMAGE_REJECTED no_vmx_attempt\n");
    } else {
        syle_platform_probe();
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
    if(cache_registered_platform_type(boot,4))syle_platform_probe();
    else log_text("NESTED.WT_PLATFORM_BLOCKED no_transition\n");
#elif defined(NESTED_UC_PLATFORM_TEST)
    if(cache_registered_platform(boot))syle_platform_probe();
    else log_text("NESTED.UC_PLATFORM_BLOCKED no_transition\n");
#elif defined(CACHE_UC_TEST)
    cache_uc_probe(boot);
#elif defined(SMP_TEST)
    smp_probe(boot);
#else
    syle_platform_probe();
#endif
    /* Verify that high frames are actually writable through the new mapping,
     * not merely counted by the allocator. No requirement on small machines. */
    auto high = krnl::mem::alloc_above(UINT64_C(0x100000000));
    if (high) {
        auto *v=reinterpret_cast<volatile uint64_t *>(high.va.get());
        for (unsigned i=0;i<512;++i) v[i]=high.pa.val^i^UINT64_C(0x5a6bd38ef091c247);
        for (unsigned i=0;i<512;++i)
            if (v[i]!=(high.pa.val^i^UINT64_C(0x5a6bd38ef091c247))) panic("HIGH RAM SELFTEST FAILED");
        for (unsigned i=0;i<512;++i) v[i]=0;
        const uint64_t high_pa = high.pa.val;
        if (!krnl::mem::free(high)) panic("HIGH RAM FREE FAILED");
        log_text("PMM.HIGH_WRITE_READ_FREE_PASS physical=");log_hex(high_pa);
    } else log_text("PMM.NO_FREE_HIGH_RAM\n");
    const auto stats = krnl::mem::info();
    log_text("PMM.ADDRESS_LIMIT=");log_hex(stats.limit);
    log_text("PMM.FREE_PAGES="); log_hex(stats.free);
    log_text("PMM.ALLOCATED_PAGES="); log_hex(stats.used);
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
