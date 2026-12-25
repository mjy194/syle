#pragma once

#include <cstddef>
#include <cstdint>

namespace krnl::pci {
    inline constexpr size_t kNvmeObsCount = 10;
    struct mmio_obs {
            bool is_nvme;
            uint64_t mmio_reads;
            uint64_t mmio_writes;
            uint64_t last_offset;
            uint64_t last_value;
            unsigned last_bar;
            unsigned last_width;
            bool last_write;
            uint32_t nvme_seen;
            uint32_t nvme_values[kNvmeObsCount];
    };

    struct status_snapshot {
            unsigned slot{};
            uint16_t bdf{};
            unsigned irq_count{};
            uint16_t guest_cmd{};
            uint16_t host_command{};
            bool guest_msi_en{};
            uint16_t guest_msix_control{};
            uint64_t msix_valid_unmasked{};
            uint64_t host_received{};
            uint64_t pending{};
            uint64_t delivered_irqs{};
            uint64_t native_bar_mask{};
            const mmio_obs *obs{};
    };

    void observe_mmio(mmio_obs &, unsigned bar, uint64_t offset, unsigned width, bool write, uint64_t value) noexcept;
    [[nodiscard]] const uint32_t *nvme_observed_offsets(unsigned *out_count) noexcept;
    void format_device_status(const status_snapshot &, void (*text)(const char *), void (*hex)(uint64_t)) noexcept;
}  // namespace krnl::pci
