#include "../../include/krnl/boot.hpp"
#include "../../include/krnl/diag.hpp"
#include "../../include/krnl/mem.hpp"
#include "../../include/hv/hv.hpp"
#include "../../include/syle/boot.h"
#include "../../include/syle/runtime_profile.h"
#include "host_runtime.hpp"

#ifdef SYLE_KERNEL

#ifdef SYLE_FIRMWARE_MANAGED
#include "second_disk.inc"
#endif

#ifdef SYLE_EARLY_STORAGE_LOG
extern "C" void firmware_crash_log_bind(const struct syle_boot_info *boot);
#endif

extern "C" void krnl_boot_handoff(const krnl::boot::handoff_context *ctx) noexcept {
    if (!ctx || !ctx->boot)
        krnl::diag::panic("INVALID BOOT HANDOFF");

    const struct syle_boot_info *boot = ctx->boot;
    (void)boot;

#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode) {
        if (boot->size != sizeof(*boot) || !syle_runtime_profile_admitted(&boot->runtime) ||
            boot->host_cpus != boot->runtime.hosts)
            krnl::diag::panic("INVALID RUNTIME PROFILE");
        if (!second_reserved(*boot))
            krnl::diag::panic("INVALID RUNTIME PROFILE OR DISK RESERVATION");
        if (boot->runtime.slots > 1) {
            second.seed = reinterpret_cast<const uint8_t *>(krnl::mem::view(boot->second_disk.base).get());
            second.overlay = reinterpret_cast<uint8_t *>(krnl::mem::view(boot->second_disk_overlay.base).get());
            if (!second.seed || !second.overlay)
                krnl::diag::panic("SECOND DISK MAPPING FAILED");
            krnl::diag::log::text("KRNL.SECOND_DISK_RESERVED base=");
            krnl::diag::log::hex(boot->second_disk.base);
            if (boot->runtime.slots == 3) {
                third.seed = second.seed;
                third.overlay = reinterpret_cast<uint8_t *>(krnl::mem::view(boot->third_disk_overlay.base).get());
                if (!third.overlay)
                    krnl::diag::panic("THIRD DISK MAPPING FAILED");
                krnl::diag::log::text("KRNL.THIRD_DISK_OVERLAY base=");
                krnl::diag::log::hex(boot->third_disk_overlay.base);
            }
        }
    }
#endif

#ifdef SYLE_EARLY_STORAGE_LOG
    firmware_crash_log_bind(boot);
#endif

    if (ctx->early_storage_configured)
        syle::mach::probe_early_storage();

#ifdef SYLE_FIRMWARE_MANAGED
    if (!boot->mode) {
#ifdef SYLE_FIRMWARE_DISK
        if (!syle::mach::bind_firmware_disk(
                krnl::mem::view(krnl::mem::hpa{boot->user_image.base}).get(),
                static_cast<size_t>(boot->user_image.size)))
            krnl::diag::panic("INVALID FIRMWARE DISK");
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
        struct syle_framebuffer mapped_fb = boot->framebuffer;
        if (mapped_fb.valid && krnl::mem::pgt::fb())
            mapped_fb.base = reinterpret_cast<uint64_t>(krnl::mem::pgt::fb().get());
        if (!syle::mach::bind_firmware_display(&mapped_fb))
            krnl::diag::panic("GUEST DISPLAY TARGET UNAVAILABLE");
        krnl::diag::log::text("DISPLAY.GOP width=");
        krnl::diag::log::hex(mapped_fb.width);
        krnl::diag::log::text(" height=");
        krnl::diag::log::hex(mapped_fb.height);
        krnl::diag::log::text(" stride=");
        krnl::diag::log::hex(mapped_fb.stride);
        if (boot->uart_present)
            krnl::diag::log::set_sink(krnl::diag::log::sink::chr);
#endif
        if (!syle::mach::install(boot->runtime))
            krnl::diag::panic("FIRMWARE MANAGEMENT BACKEND UNAVAILABLE");
        if (!ctx->start_user)
            krnl::diag::panic("RING3 HANDOFF UNAVAILABLE");
        ctx->start_user(boot);
    }
#endif

    syle::hv::probe_platform();
}

#endif /* SYLE_KERNEL */
