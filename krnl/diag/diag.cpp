#include "../../include/krnl/diag.hpp"

#ifndef SYLE_DIAG_STANDALONE_TEST
extern "C" {
void log_text(const char *s);
void log_output_mode(unsigned mode);
__attribute__((noreturn)) void panic(const char *message);
#ifdef SYLE_KERNEL_DEBUG
void host_debug_stop(const char *reason, void (*inspect)(void), bool (*read)(uint64_t, uint64_t *));
#endif
}
#endif

namespace krnl::diag {

    namespace {

        constexpr size_t kRingCap = 262144u - 16u;

        struct ring_state final {
            char buf[kRingCap]{};
            size_t head{};  // oldest byte index
            size_t len{};   // valid bytes in [0, kRingCap]
            uint64_t base_seq{};
            uint64_t dropped{};
            log::sink mode{log::sink::both};
            log::hooks bound{};
        };

        constinit ring_state g_ring{};

        void emit_early_chr(char c) noexcept {
#ifdef SYLE_KERNEL
            // Independent early debug COM1 output (no dependency on dev).
            auto in8 = [](uint16_t port) noexcept -> uint8_t {
                uint8_t v = 0u;
                __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(port));
                return v;
            };
            auto out8 = [](uint16_t port, uint8_t v) noexcept {
                __asm__ volatile("outb %0,%1" ::"a"(v), "Nd"(port));
            };
            if (in8(0x3fdu) == 0xffu)
                return;
            auto put_raw = [&](char ch) noexcept {
                for (unsigned i = 0u; i < 10000u; ++i) {
                    if ((in8(0x3fdu) & 0x20u) != 0u) {
                        out8(0x3f8u, static_cast<uint8_t>(ch));
                        return;
                    }
                }
            };
            if (c == '\n')
                put_raw('\r');
            put_raw(c);
#else
            (void)c;
#endif
        }

        void emit_early_fb(char c) noexcept {
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL)
            char s[2]{c, '\0'};
            // Route through early GOP console only when no managed fb sink is bound.
            // (runtime.c handles console_putc; avoid double-printing UART by respecting mode.)
            (void)s;
#else
            (void)c;
#endif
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
#endif

    }  // namespace

    namespace log {

        void set_sink(sink mode) noexcept {
            g_ring.mode = mode;
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL)
            log_output_mode(static_cast<unsigned>(mode));
#endif
        }

        sink get_sink() noexcept {
            return g_ring.mode;
        }

        void bind_sink(const hooks &h) noexcept {
            g_ring.bound = h;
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
            host_debug_stop(reason, (c && c->inspect) ? dbg_inspect_trampoline : nullptr,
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
