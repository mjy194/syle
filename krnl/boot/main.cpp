#include "../../include/krnl/boot.hpp"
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

bool krnl_acpi_init(const struct syle_boot_info *);
extern char __rodata_start[];
}

namespace {

    constinit krnl::boot::handoff_hooks g_handoff_hooks{};

#if !defined(FAULT_TEST) && !defined(SMOKE_TEST)
    [[noreturn]] void start_user_entry(const syle_boot_info *boot) noexcept {
        ring3_start(boot);
    }
#endif

}  // namespace

namespace krnl::boot {

    void set_handoff_hooks(const handoff_hooks &hooks) noexcept {
        g_handoff_hooks = hooks;
    }

}  // namespace krnl::boot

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
    log_text("SYLE.KRNL_ENTRY\nBOOT_INFO.V4\n");
    log_text("BOOT.MAP_BYTES="); log_hex(boot->memory_map_bytes);
    log_text("BOOT.IMAGE_BASE="); log_hex(boot->image.base);
    log_text("BOOT.KERNEL_BASE="); log_hex(boot->kernel_image.base);
    log_text("BOOT.ACPI_RSDP="); log_hex(boot->acpi_rsdp);
    log_text("BOOT.NO_RECLAIM (firmware reservations retained)\n");
    log_text("STAGE0.POST_EBS\n");
    log_text("IDT+IST READY\n");
    if (!krnl::mem::init(boot)) panic("INVALID PHYSICAL MEMORY MAP");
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
#ifdef SMP_TEST
    smp_probe(boot);
#else
    krnl::boot::handoff_context ctx{};
    ctx.boot = boot;
    ctx.early_storage_configured = (SYLE_PLATFORM_BLOCK_TRANSPORT != HOST_BLOCK_NONE);
#if !defined(FAULT_TEST) && !defined(SMOKE_TEST)
    ctx.start_user = start_user_entry;
#endif
    if (g_handoff_hooks.on_platform_ready)
        g_handoff_hooks.on_platform_ready(ctx);
    else
        krnl_boot_handoff(&ctx);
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
    static unsigned char nx_data[4096] __attribute__((aligned(4096)));
    *(volatile unsigned char *)nx_data = 0xc3;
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
    if (boot->mode == 0)
        ring3_start(boot);
    log_text("KRNL.DIAGNOSTIC_IDLE\n");
#endif
    for (;;) __asm__ volatile ("hlt");
}
