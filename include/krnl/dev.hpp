#ifndef SYLE_KRNL_DEV_HPP
#define SYLE_KRNL_DEV_HPP

#include <cstddef>
#include <cstdint>

#include "mem.hpp"

namespace krnl::dev {

    // Abstract character device (byte stream, hides UART details).
    namespace chr {
        inline constexpr int kEmpty = -1;
        inline constexpr int kUnavailable = -2;
        inline constexpr int kLineError = -3;

        [[nodiscard]] bool ready() noexcept;
        [[nodiscard]] size_t rd(uint8_t *buf, size_t max_len) noexcept;
        [[nodiscard]] size_t wr(const uint8_t *buf, size_t len) noexcept;
        [[nodiscard]] int getc() noexcept;
        void putc(uint8_t ch) noexcept;
    }  // namespace chr

    // Abstract input device (hides USB HID / i8042 details).
    namespace inp {
        struct ptr_evt final {
            uint8_t btns{};  // bit 0: left, bit 1: right, bit 2: middle
            int8_t dx{};
            int8_t dy{};
        };

        struct key_evt final {
            uint8_t code{};
            bool ext{};
            bool released{};
        };

        [[nodiscard]] bool ptr_ready() noexcept;
        [[nodiscard]] bool poll_ptr(ptr_evt &out) noexcept;
        [[nodiscard]] bool key_ready() noexcept;
        [[nodiscard]] bool poll_key(key_evt &out) noexcept;
    }  // namespace inp

    // Framebuffer metadata.
    namespace fb {
        enum class fmt : uint8_t { rgbx8 = 0, bgrx8 = 1 };

        struct info final {
            krnl::ptr<std::byte> va{};
            uint64_t pa{};
            uint64_t size{};
            uint32_t width{};
            uint32_t height{};
            uint32_t stride{};
            fmt format{fmt::rgbx8};
            bool valid{};
        };

        void register_info(const info &fb) noexcept;
        [[nodiscard]] info get() noexcept;
        [[nodiscard]] bool ready() noexcept;
    }  // namespace fb

    // Block device handle (no usb() exposure, no Guest OS macros).
    namespace blk {
        inline constexpr uint32_t kSectorSize = 512u;

        enum class prog : uint8_t { rejected, pending, done };

        class dev final {
            public:
                constexpr dev() noexcept = default;
                ~dev() noexcept {
                    if (_open)
                        __builtin_trap();
                }
                dev(const dev &) = delete;
                dev &operator=(const dev &) = delete;

                [[nodiscard]] bool open_boot() noexcept;
                [[nodiscard]] bool close() noexcept;
                [[nodiscard]] bool is_open() const noexcept { return _open; }
                [[nodiscard]] uint64_t sectors() const noexcept { return _sectors; }

                [[nodiscard]] bool rd(uint64_t lba, uint8_t out[kSectorSize]) noexcept;
                [[nodiscard]] bool wr(uint64_t lba, const uint8_t in[kSectorSize]) noexcept;
                [[nodiscard]] bool flush() noexcept;
                [[nodiscard]] prog svc(void (*work)(void *), void *ctx) noexcept;

            private:
                void *_impl{};
                uint64_t _sectors{};
                bool _open{};
        };
    }  // namespace blk

    // PCI capabilities (transparent ECAM via internal ACPI MCFG; no Linux-style bus abstraction).
    namespace pci {
        struct bdf final {
            uint16_t seg{};
            uint8_t bus{};
            uint8_t dev{};
            uint8_t fn{};

            [[nodiscard]] constexpr uint16_t packed() const noexcept {
                return static_cast<uint16_t>((static_cast<uint16_t>(bus) << 8u) |
                                             (static_cast<uint16_t>(dev & 0x1fu) << 3u) |
                                             static_cast<uint16_t>(fn & 0x7u));
            }
        };

        struct desc final {
            bdf loc{};
            uint16_t vid{};
            uint16_t did{};
            uint32_t cls{};
            uint8_t hdr{};
            bool has_msi{};
            bool has_msix{};
            bool dma_ok{};
            bool host_resv{};
        };

        struct bar final {
            uint64_t pa{};
            uint64_t size{};
            uint32_t flags{};
            bool io{};
            bool wide{};
        };

        [[nodiscard]] uint32_t scan(desc *out, uint32_t max_cnt) noexcept;
        [[nodiscard]] bool host_resv(bdf loc) noexcept;
        [[nodiscard]] uint32_t cfg_rd32(bdf loc, uint16_t off) noexcept;
        void cfg_wr32(bdf loc, uint16_t off, uint32_t val) noexcept;
        void cfg_wr16(bdf loc, uint16_t off, uint16_t val) noexcept;

        // Owning physical PCI function handle (fail-closed: explicit restore() required).
        class fn final {
            public:
                constexpr fn() noexcept = default;
                ~fn() noexcept {
                    if (_held)
                        __builtin_trap();
                }
                fn(const fn &) = delete;
                fn &operator=(const fn &) = delete;

                [[nodiscard]] bool acquire(bdf loc) noexcept;
                [[nodiscard]] bool quiesce(uint32_t polls = 1000u) noexcept;
                [[nodiscard]] bool probe_bars(bar (&out)[6]) noexcept;
                [[nodiscard]] bool restore() noexcept;
                [[nodiscard]] bool held() const noexcept { return _held; }
                [[nodiscard]] bdf loc() const noexcept { return _loc; }

                [[nodiscard]] uint32_t rd32(uint16_t off) const noexcept;
                void wr32(uint16_t off, uint32_t val) noexcept;
                void wr16(uint16_t off, uint16_t val) noexcept;

            private:
                bdf _loc{};
                uint16_t _saved_cmd{};
                uint8_t _msi_cap{};
                uint8_t _msix_cap{};
                uint8_t _pm_cap{};
                bool _held{};
        };
    }  // namespace pci

}  // namespace krnl::dev

#endif /* SYLE_KRNL_DEV_HPP */
