#include "../../include/syle/boot.h"
#include "../../include/syle/boot_validate.h"
#include "../arch/x86_64/exceptions.h"
#ifdef SYLE_KERNEL_DEBUG
#include "../diag/kernel_debugger.h"
#endif

extern void krnl_diag_serial_probe(void);
extern void krnl_diag_set_uart_present(int present);
extern int syle_boot_console_bind(const struct syle_framebuffer *framebuffer);

/* Independent kernel startup entry. Diagnostics and UART/FB routing are owned
 * by krnl/diag; boot-time framebuffer console is decoupled via callback registration. */
__attribute__((noreturn)) void kernel_runtime(const struct syle_boot_info *boot) {
    exceptions_init();
    krnl_diag_serial_probe();
    /* boot is trusted loader-owned memory but its version is checked before
     * interpreting framebuffer metadata. The full contract is checked in main. */
    if (!syle_boot_info_valid(boot)) panic("INVALID BOOT INFO");
    krnl_diag_set_uart_present(boot->uart_present == 1);
    int fb_ok = syle_boot_console_bind(&boot->framebuffer);
    log_text("KRNL.STANDALONE_ELF\nKRNL.OWN_STARTUP_STACK\n");
#ifdef SYLE_KERNEL_DEBUG
    kernel_debug_stop("kernel startup", 0);
#endif
    /* Downstream PMM/paging must see the same disabled-screen decision. */
    static struct syle_boot_info normalized;
    normalized = *boot;
    if (!fb_ok) normalized.framebuffer = (struct syle_framebuffer){0};
    syle_main(&normalized);
}
