#include "../../include/krnl/diag.hpp"
#include "uart_input.h"

#ifndef SYLE_DIAG_STANDALONE_TEST
extern "C" {
__attribute__((noreturn)) void panic(const char *message);
#ifdef SYLE_KERNEL_DEBUG
void kernel_debug_stop_ctx(const char *reason, void (*inspect)(void),
                           bool (*read)(uint64_t, uint64_t *));
void kernel_debug_set_cmd_handler(bool (*handler)(const char *cmd));
#endif
}
#endif

#ifdef SYLE_DIAG_HOST_TEST
extern "C" {
uint8_t diag_test_in8(uint16_t port);
void diag_test_out8(uint16_t port, uint8_t value);
}
#endif

namespace krnl::diag {

    namespace {

        constexpr size_t kRingCap = 262144u - 16u;
        constexpr unsigned kDefaultSerialPollBudget = 10000u;

        struct boot_fb_ops final {
            void (*putc)(char c){};
            void (*panic_style)(){};
            void (*rebind_base)(void *va){};
        };

        struct ring_state final {
            char buf[kRingCap]{};
            size_t head{};  // oldest byte index
            size_t len{};   // valid bytes in [0, kRingCap]
            uint64_t base_seq{};
            uint64_t dropped{};
            log::sink mode{log::sink::both};
            log::hooks bound{};
            boot_fb_ops boot_fb{};
            bool uart_present{};
            unsigned serial_poll_budget{};
        };

        constinit ring_state g_ring{};

        uint8_t port_in8(uint16_t port) noexcept {
#ifdef SYLE_DIAG_HOST_TEST
            return diag_test_in8(port);
#elif defined(SYLE_KERNEL)
            uint8_t v = 0u;
            __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(port));
            return v;
#else
            (void)port;
            return 0xffu;
#endif
        }

#if defined(SYLE_KERNEL) || defined(SYLE_DIAG_HOST_TEST)
        void port_out8(uint16_t port, uint8_t v) noexcept {
#ifdef SYLE_DIAG_HOST_TEST
            diag_test_out8(port, v);
#else
            __asm__ volatile("outb %0,%1" ::"a"(v), "Nd"(port));
#endif
        }
#endif

        uint8_t uart_read8_cb(void *, uint16_t port) {
            return port_in8(port);
        }

        void serial_probe_impl() noexcept {
#if defined(SYLE_KERNEL) || defined(SYLE_DIAG_HOST_TEST)
            if (port_in8(0x3fdu) == 0xffu)
                return;
            port_out8(0x3ffu, 0x5au);
            if (port_in8(0x3ffu) != 0x5au)
                return;
            port_out8(0x3f9u, 0u);
            port_out8(0x3fbu, 0x80u);
            port_out8(0x3f8u, 1u);
            port_out8(0x3f9u, 0u);
            port_out8(0x3fbu, 3u);
            port_out8(0x3fau, 0xc7u);
            port_out8(0x3fcu, 0x0bu);
            g_ring.uart_present = true;
#endif
        }

        void serial_putc_raw(char c) noexcept {
#if defined(SYLE_KERNEL) || defined(SYLE_DIAG_HOST_TEST)
            if (!g_ring.uart_present)
                return;
            const unsigned budget = g_ring.serial_poll_budget ? g_ring.serial_poll_budget : kDefaultSerialPollBudget;
            for (unsigned i = 0u; i < budget; ++i) {
                if ((port_in8(0x3fdu) & 0x20u) != 0u) {
                    port_out8(0x3f8u, static_cast<uint8_t>(c));
                    return;
                }
            }
            g_ring.uart_present = false;
#else
            (void)c;
#endif
        }

        void emit_early_chr(char c) noexcept {
            if (c == '\n')
                serial_putc_raw('\r');
            serial_putc_raw(c);
        }

        void emit_early_fb(char c) noexcept {
            if (g_ring.boot_fb.putc)
                g_ring.boot_fb.putc(c);
        }

        void push_char(char c) noexcept {
            if (g_ring.len < kRingCap) {
                const size_t tail = (g_ring.head + g_ring.len) % kRingCap;
                g_ring.buf[tail] = c;
                ++g_ring.len;
            } else {
                g_ring.buf[g_ring.head] = c;
                g_ring.head = (g_ring.head + 1u) % kRingCap;
                ++g_ring.base_seq;
                ++g_ring.dropped;
            }

            if (g_ring.mode != log::sink::fb) {
                if (g_ring.bound.chr_putc)
                    g_ring.bound.chr_putc(g_ring.bound.ctx, c);
                else
                    emit_early_chr(c);
            }
            if (g_ring.mode != log::sink::chr) {
                if (g_ring.bound.fb_putc)
                    g_ring.bound.fb_putc(g_ring.bound.ctx, c);
                else
                    emit_early_fb(c);
            }
        }

        constinit dbg::ctx g_dbg_active{};
        constinit bool g_dbg_has_active{};
        constinit dbg::cmd_fn g_dbg_cmd_handler{};

#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL_DEBUG)
        void dbg_inspect_trampoline() {
            if (g_dbg_has_active && g_dbg_active.inspect)
                g_dbg_active.inspect(g_dbg_active.user);
        }

        bool dbg_read_trampoline(uint64_t addr, uint64_t *val) {
            if (!val || !g_dbg_has_active || !g_dbg_active.read_mem)
                return false;
            return g_dbg_active.read_mem(g_dbg_active.user, addr, *val);
        }

        bool dbg_cmd_trampoline(const char *cmd) {
            return g_dbg_cmd_handler && g_dbg_cmd_handler(cmd);
        }
#endif

    }  // namespace

    namespace log {

        void set_sink(sink mode) noexcept {
            g_ring.mode = mode;
        }

        sink get_sink() noexcept {
            return g_ring.mode;
        }

        void bind_sink(const hooks &h) noexcept {
            g_ring.bound = h;
        }

        void rebind_fb(void *va) noexcept {
            if (g_ring.boot_fb.rebind_base && va)
                g_ring.boot_fb.rebind_base(va);
        }

        void fb_panic_style() noexcept {
            if (g_ring.boot_fb.panic_style)
                g_ring.boot_fb.panic_style();
        }

        void serial_probe() noexcept {
            serial_probe_impl();
        }

        void set_uart_present(bool present) noexcept {
            g_ring.uart_present = present;
        }

        void serial_drain_mode() noexcept {
            g_ring.serial_poll_budget = 1000000u;
            if (!g_ring.uart_present)
                serial_probe_impl();
        }

        int uart_getc() noexcept {
            return krnl_uart_poll(g_ring.uart_present, nullptr, uart_read8_cb);
        }

        void write(const char *buf, size_t len) noexcept {
            if (!buf || len == 0u)
                return;
            for (size_t i = 0u; i < len; ++i)
                push_char(buf[i]);
        }

        void text(const char *s) noexcept {
            if (!s)
                return;
            while (*s)
                push_char(*s++);
        }

        void hex(uint64_t val) noexcept {
            static constexpr char kHex[] = "0123456789abcdef";
            push_char('0');
            push_char('x');
            for (int shift = 60; shift >= 0; shift -= 4)
                push_char(kHex[(val >> shift) & 0xfu]);
            push_char('\n');
        }

        ring_view ring() noexcept {
            return {g_ring.buf, kRingCap, g_ring.head, g_ring.len, g_ring.base_seq, g_ring.dropped};
        }

        size_t copy_ring(char *dst, size_t max_len) noexcept {
            if (!dst || max_len == 0u || g_ring.len == 0u)
                return 0u;
            const size_t take = (g_ring.len < max_len) ? g_ring.len : max_len;
            const size_t skip = g_ring.len - take;
            const size_t start = (g_ring.head + skip) % kRingCap;
            const size_t first = (kRingCap - start < take) ? (kRingCap - start) : take;
            for (size_t i = 0u; i < first; ++i)
                dst[i] = g_ring.buf[start + i];
            for (size_t i = first; i < take; ++i)
                dst[i] = g_ring.buf[i - first];
            return take;
        }

    }  // namespace log

    namespace dbg {

        void set_cmd_handler(cmd_fn fn) noexcept {
            g_dbg_cmd_handler = fn;
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL_DEBUG)
            kernel_debug_set_cmd_handler(fn ? dbg_cmd_trampoline : nullptr);
#endif
        }

        void stop(const char *reason, const ctx *c) noexcept {
            if (reason) {
                log::text("DBG.STOP ");
                log::text(reason);
                log::text("\n");
            }
            if (c) {
                g_dbg_active = *c;
                g_dbg_has_active = true;
            } else {
                g_dbg_active = {};
                g_dbg_has_active = false;
            }
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL_DEBUG)
            kernel_debug_stop_ctx(reason, (c && c->inspect) ? dbg_inspect_trampoline : nullptr,
                                  (c && c->read_mem) ? dbg_read_trampoline : nullptr);
#else
            if (c && c->inspect)
                c->inspect(c->user);
#endif
            g_dbg_active = {};
            g_dbg_has_active = false;
        }

    }  // namespace dbg

    [[noreturn]] void panic(const char *msg) noexcept {
        if (msg) {
            log::text("PANIC: ");
            log::text(msg);
            log::text("\n");
        }
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL)
        ::panic(msg ? msg : "KRNL PANIC");
#else
        __builtin_trap();
#endif
    }

}  // namespace krnl::diag

/* Unified C-linkage diagnostic entry points backed by the single krnl::diag ring. */
extern "C" {

void krnl_diag_register_boot_fb(void (*putc_fn)(char), void (*panic_style_fn)(void),
                                void (*rebind_base_fn)(void *)) {
    krnl::diag::g_ring.boot_fb = {putc_fn, panic_style_fn, rebind_base_fn};
}

void krnl_diag_serial_probe(void) {
    krnl::diag::log::serial_probe();
}

void krnl_diag_set_uart_present(int present) {
    krnl::diag::log::set_uart_present(present != 0);
}

#ifdef SYLE_DIAG_HOST_TEST
int krnl_diag_test_uart_present(void) {
    return krnl::diag::g_ring.uart_present ? 1 : 0;
}

void krnl_diag_test_serial_putc(char c) {
    krnl::diag::serial_putc_raw(c);
}
#endif

void krnl_diag_fb_panic_style(void) {
    krnl::diag::log::fb_panic_style();
}

int krnl_diag_uart_getc(void) {
    return krnl::diag::log::uart_getc();
}

unsigned krnl_diag_serial_begin(void) {
    if (!krnl::diag::g_ring.uart_present)
        krnl::diag::log::serial_probe();
    const unsigned prev = static_cast<unsigned>(krnl::diag::log::get_sink());
    krnl::diag::log::set_sink(krnl::diag::log::sink::chr);
    return prev;
}

void log_output_mode(unsigned mode) {
    if (mode > 2u)
        mode = 0u;
    krnl::diag::log::set_sink(static_cast<krnl::diag::log::sink>(mode));
}

void log_serial_drain_mode(void) {
    krnl::diag::log::serial_drain_mode();
}

void log_text(const char *s) {
    krnl::diag::log::text(s);
}

void log_hex(uint64_t value) {
    krnl::diag::log::hex(value);
}

uint64_t krnl_log_base(void) {
    return krnl::diag::log::ring().base_seq;
}

const char *krnl_log_buffer(size_t *len_out) {
    const auto rv = krnl::diag::log::ring();
    if (len_out) {
        const size_t tail_avail = (rv.head + rv.len <= rv.cap) ? rv.len : (rv.cap - rv.head);
        *len_out = tail_avail;
    }
    return rv.buf + rv.head;
}

}  // extern "C"
