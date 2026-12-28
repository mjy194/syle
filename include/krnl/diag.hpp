#ifndef SYLE_KRNL_DIAG_HPP
#define SYLE_KRNL_DIAG_HPP

#include <cstddef>
#include <cstdint>

namespace krnl::diag {

    // Core diagnostic logging (.bss circular ring buffer + early UART/GOP + late-bound sink).
    namespace log {
        enum class sink : uint8_t {
            both = 0,
            chr = 1,
            fb = 2,
        };

        struct hooks final {
            void (*chr_putc)(void *ctx, char c) noexcept {};
            void (*fb_putc)(void *ctx, char c) noexcept {};
            void *ctx{};
        };

        struct ring_view final {
            const char *buf{};
            size_t cap{};
            size_t head{};
            size_t len{};
            uint64_t base_seq{};
            uint64_t dropped{};
        };

        void set_sink(sink mode) noexcept;
        [[nodiscard]] sink get_sink() noexcept;
        void bind_sink(const hooks &h) noexcept;
        void rebind_fb(void *va) noexcept;
        void fb_panic_style() noexcept;
        void serial_probe() noexcept;
        void set_uart_present(bool present) noexcept;
        void serial_drain_mode() noexcept;
        [[nodiscard]] int uart_getc() noexcept;

        void write(const char *buf, size_t len) noexcept;
        void text(const char *s) noexcept;
        void hex(uint64_t val) noexcept;

        [[nodiscard]] ring_view ring() noexcept;
        [[nodiscard]] size_t copy_ring(char *dst, size_t max_len) noexcept;
    }  // namespace log

    // Checkpoint / failure log persistence (sole bridge to dev::blk).
    namespace ckpt {
        using persist_fn = bool (*)() noexcept;

        void bind(persist_fn save_fn, persist_fn flt_fn) noexcept;
        [[nodiscard]] bool save() noexcept;
        [[nodiscard]] bool save_flt() noexcept;
    }  // namespace ckpt

    // Interactive / fatal debug break with optional inspection context.
    namespace dbg {
        using cmd_fn = bool (*)(const char *cmd) noexcept;

        struct ctx final {
            void (*inspect)(void *user) noexcept {};
            bool (*read_mem)(void *user, uint64_t addr, uint64_t &val) noexcept {};
            void *user{};
        };

        void set_cmd_handler(cmd_fn fn) noexcept;
        void stop(const char *reason, const ctx *c = nullptr) noexcept;
    }  // namespace dbg

    [[noreturn]] void panic(const char *msg) noexcept;

}  // namespace krnl::diag

#endif /* SYLE_KRNL_DIAG_HPP */
