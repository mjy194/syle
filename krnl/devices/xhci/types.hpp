#ifndef SYLE_KRNL_XHCI_TYPES_HPP
#define SYLE_KRNL_XHCI_TYPES_HPP

#include <cstddef>
#include <cstdint>

#include "../../../include/krnl/mem.hpp"
#include "../../../include/krnl/page.hpp"

namespace krnl::devices::xhci {

    enum class state : uint8_t { empty, mapped, ready, failed, stopping };

    struct dma_page final {
            krnl::mem::page page{};
            size_t bytes{};

            [[nodiscard]] uint64_t physical() const noexcept { return page.physical.value; }
            [[nodiscard]] std::byte *data() const noexcept { return page.view.get(); }
            [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(page); }
    };

    struct ring final {
            dma_page backing{};
            uint32_t index{};
            uint8_t cycle{};
    };

    struct controller final {
            krnl::page::mapping bar{};
            krnl::page::mapping runtime{};
            krnl::page::mapping doorbell{};
            ring command{};
            ring event{};
            dma_page dcbaa{};
            state status{state::empty};
            uint8_t bus{}, device{}, function{};
            uint32_t slots{}, ports{}, context_bytes{};
    };

    struct bot_transport final {
            controller *owner{};
            dma_page scratch{};
            ring bulk_in{};
            ring bulk_out{};
            uint32_t tag{};
            uint64_t base_lba{}, sectors{};
            bool suspended{}, failed{};
    };

    struct block_device final {
            bot_transport *transport{};
            uint64_t sectors{};
            bool bound{}, closing{}, failed{};
    };

    struct pointer_device final {
            controller *owner{};
            dma_page report{};
            ring interrupt{};
            unsigned slot{}, endpoint{}, packet{};
            bool ready{}, completed{};
    };

}  // namespace krnl::devices::xhci

#endif /* SYLE_KRNL_XHCI_TYPES_HPP */
