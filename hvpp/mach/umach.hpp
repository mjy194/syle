#pragma once

#include <cstdint>
#include "../support/atomic_tx_guard.hpp"

struct syle_runtime_profile;

namespace syle::mach {

    enum class stor : uint8_t { virtio, nvme };
    enum class acpi : uint8_t { min, full };

    struct uconf {
        acpi acpi_mode{acpi::min};
        stor stor_mode{stor::virtio};
        uint32_t vcpus{1};
        uint64_t ram_sz{0};
        uint64_t gen{0};
        bool nested{false};
        bool pt{false};
        bool warm_rst{false};
        bool msr_bmp{false};
        bool high_ram{false};
        bool tsc_sync{false};
        bool s5_menu{false};

        constexpr bool valid() const noexcept {
            return vcpus && vcpus <= 128 &&
                   (acpi_mode == acpi::min || acpi_mode == acpi::full) &&
                   (stor_mode == stor::virtio || stor_mode == stor::nvme);
        }
    };

    [[nodiscard]] bool install() noexcept;
    [[nodiscard]] bool install(const syle_runtime_profile &profile) noexcept;

    // Serialized by the VMM. Readiness is a platform receipt, not guest power state.
    class umach final {
        public:
            struct bridge {
                void *ctx{};
                bool (*quiesce_all)(void *) noexcept {};
                bool (*flush_storage)(void *) noexcept {};
                bool (*release_all)(void *) noexcept {};
                bool (*assemble)(void *, uint64_t bytes, uint32_t vcpus, acpi mode) noexcept {};
            };

            umach() noexcept = default;
            umach(const umach &) = delete;
            umach &operator=(const umach &) = delete;

            [[nodiscard]] bool bind_bridge(bridge *b) noexcept;
            [[nodiscard]] bool conf(const uconf &c) noexcept;
            [[nodiscard]] bool set_stor(stor s) noexcept;
            [[nodiscard]] bool setup() noexcept;

            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool flush() noexcept;
            [[nodiscard]] bool reap() noexcept;
            bool ready() const noexcept;
            bool faulted() const noexcept;
            const uconf &cur_conf() const noexcept;

        private:
            enum class op : uint8_t { quiesce, flush };

            bool perform(op action) noexcept;
            bool setup_ram(uint64_t bytes) noexcept;

            uconf _conf{};
            bridge *_bridge{};
            syle::detail::atomic_tx_state _tx{};
            bool _configured{};
            bool _assembled{};
    };

}  // namespace syle::mach
