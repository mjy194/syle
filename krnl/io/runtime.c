#include "../../include/syle/boot.h"
#include "../../include/syle/boot_validate.h"
#include "../../efi/src/console.h"
#include "../arch/x86_64/exceptions.h"
#ifdef SYLE_KERNEL_DEBUG
#include "kernel_debugger.h"
#endif

/* Independent kernel diagnostics. UART was initialized by EFI; no firmware
 * service or EFI library is called by this separately linked ELF image. */
static int uart_present;
static unsigned output_mode;
static char klog_buf[262144 - 16]; /* payload capacity of SYLELOG1 */
static uint64_t klog_base;
uint64_t krnl_log_base(void) { return klog_base; }
static size_t klog_len;
const char *krnl_log_buffer(size_t *len_out) {
    if (len_out) *len_out = klog_len;
    return klog_buf;
}
void log_output_mode(unsigned mode) { output_mode = mode; }
static inline uint8_t in8(uint16_t port) {
#ifdef SYLE_DIAG_HOST_TEST
    extern uint8_t diag_test_in8(uint16_t);
    return diag_test_in8(port);
#else
    uint8_t value;
    __asm__ volatile("inb %1,%0" : "=a"(value) : "Nd"(port));
    return value;
#endif
}
static inline void out8(uint16_t port, uint8_t value) {
#ifdef SYLE_DIAG_HOST_TEST
    extern void diag_test_out8(uint16_t, uint8_t);
    diag_test_out8(port, value);
#else
    __asm__ volatile("outb %0,%1" :: "a"(value), "Nd"(port));
#endif
}
/* A corrupt boot_info must not suppress every diagnostic. Probe the known
 * legacy debug UART independently without trusting any ABI field. */
static void serial_probe(void) {
    if (in8(0x3fd) == 0xff) return;
    out8(0x3ff, 0x5a);
    if (in8(0x3ff) != 0x5a) return;
    out8(0x3f9, 0); out8(0x3fb, 0x80);
    out8(0x3f8, 1); out8(0x3f9, 0);
    out8(0x3fb, 3); out8(0x3fa, 0xc7); out8(0x3fc, 0x0b);
    uart_present = 1;
}
#ifdef SYLE_CONSOLE_SERIAL_DRAIN
static unsigned serial_poll_budget=1000000;
/* Only after guest execution has stopped: socket transport may be descheduled
 * while the bounded diagnostic dump drains. Never changes VMX/guest budgets. */
void log_serial_drain_mode(void){serial_poll_budget=1000000;if(!uart_present)serial_probe();}
#else
#define serial_poll_budget 10000u
#endif
static void serial_putc(char c) {
    if (!uart_present) return;
    for (unsigned i = 0; i < serial_poll_budget; ++i) {
        if (in8(0x3fd) & 0x20) { out8(0x3f8, (uint8_t)c); return; }
    }
    uart_present = 0; /* One exhausted polling budget disables the channel. */
}
#if defined(SYLE_HOST_UART_INPUT) || defined(SYLE_KERNEL_DEBUG)
#include "host_uart_input.h"
static uint8_t host_uart_read8(void *ctx,uint16_t port) {
    (void)ctx;return in8(port);
}
int host_console_recv(void) {
    return host_uart_poll(uart_present!=0,0,host_uart_read8);
}
#endif
#ifdef SYLE_KERNEL_DEBUG
unsigned kernel_debug_serial_begin(void) {
    if (!uart_present) serial_probe();
    unsigned previous = output_mode;
    log_output_mode(1);
    return previous;
}
#endif
static void log_char(char c) {
    if (klog_len == sizeof klog_buf) {
        size_t discard = klog_len / 2;
        while (discard < klog_len && klog_buf[discard-1] != '\n') discard++;
        if (discard == klog_len) discard = klog_len / 2;
        for (size_t i = discard; i < klog_len; i++) klog_buf[i-discard] = klog_buf[i];
        klog_len -= discard;
        klog_base += discard;
    }
    klog_buf[klog_len++] = c;
    if (output_mode != 2) {
        if (c == '\n') serial_putc('\r');
        serial_putc(c);
    }
    if (output_mode != 1) console_putc(c);
}
void log_text(const char *s) { while (*s) log_char(*s++); }
void log_hex(uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    log_text("0x");
    for (int shift = 60; shift >= 0; shift -= 4)
        log_char(digits[(value >> shift) & 15]);
    log_text("\n");
}
__attribute__((noreturn)) void kernel_runtime(const struct syle_boot_info *boot) {
    exceptions_init();
    serial_probe();
    /* boot is trusted loader-owned memory but its version is checked before
     * interpreting framebuffer metadata. The full contract is checked in main. */
    if (!syle_boot_info_valid(boot)) panic("INVALID BOOT INFO");
    uart_present = boot->uart_present == 1;
    console_bind(&boot->framebuffer);
    log_text("KRNL.STANDALONE_ELF\nKRNL.OWN_STARTUP_STACK\n");
#ifdef SYLE_KERNEL_DEBUG
    kernel_debug_stop("kernel startup", 0);
#endif
    /* Downstream PMM/paging must see the same disabled-screen decision. */
    static struct syle_boot_info normalized;
    normalized = *boot;
    if (!console_available()) normalized.framebuffer = (struct syle_framebuffer){0};
    syle_main(&normalized);
}
