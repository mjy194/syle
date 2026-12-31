#ifndef SYLE_VM_DEVICES_PT_DEVICE_HPP
#define SYLE_VM_DEVICES_PT_DEVICE_HPP

#include <cstddef>
#include <cstdint>

#include "dev_ops.hpp"
#include "pci_pt_mapping.h"

namespace syle {

    class pt_bar_routes;

    constexpr unsigned kPtMaxMsixEntries = 8u;

    struct pt_bar {
            uint64_t guest_base{};
            uint64_t host_base{};
            uint64_t size{};
            uint32_t flags{};
            bool mmio_registered{};
            bool wide{};
            bool probe_lo{};
            bool probe_hi{};
    };

    struct pt_msix_entry {
            uint32_t addr_lo{};
            uint32_t addr_hi{};
            uint32_t data{};
            uint32_t unmasked{}; /* 0 = masked by default (zero-initialized in .bss), 1 = unmasked */
    };

    struct pt_guest_state {
            bool valid{};
            uint16_t bdf{};
            uint16_t guest_cmd{};
            uint16_t guest_msix_ctrl{};
            bool guest_msi_en{};
            uint64_t guest_msi_addr{};
            uint16_t guest_msi_data{};
            pt_msix_entry guest_msix[kPtMaxMsixEntries]{};
    };

    struct pt_host_cfg_ops {
            void *ctx{};
            uint32_t (*read32)(void *ctx, uint8_t off) noexcept {};
            void (*write32)(void *ctx, uint8_t off, uint32_t val) noexcept {};
            void (*write16)(void *ctx, uint8_t off, uint16_t val) noexcept {};
            void (*on_guest_cmd_write)(void *ctx, uint16_t cmd) noexcept {};
            void (*sync_irqs)(void *ctx) noexcept {};
            bool (*bar_mmio_rw)(void *ctx, unsigned bar_idx, uint64_t off, uint8_t width, bool write,
                                uint64_t &val) noexcept {};
    };

    struct pt_device {
            constexpr pt_device() noexcept = default;
            pt_device(const pt_device &) = delete;
            pt_device &operator=(const pt_device &) = delete;

            pt_bar bars[6]{};
            uint8_t guest_pci_slot{};
            uint8_t msi_cap{};
            uint8_t msix_cap{};
            uint8_t pm_cap{};
            bool msi_64bit{};
            bool has_msix{};
            bool has_msix_pba{};
            bool hide_msix_cap{};
            bool hide_msix_link_is_cap_ptr{};
            uint8_t hide_msix_link_off{};
            uint8_t hide_msix_next{};
            uint16_t msix_phys_count{};
            uint8_t msix_table_bar{};
            uint64_t msix_table_off{};
            uint8_t msix_pba_bar{};
            uint64_t msix_pba_off{};
            uint16_t guest_cmd{};
            uint16_t guest_msix_ctrl{};
            bool guest_msi_en{};
            uint64_t guest_msi_addr{};
            uint16_t guest_msi_data{};
            pt_msix_entry guest_msix[kPtMaxMsixEntries]{};

            void reset_guest_state() noexcept;

            void clear_bars() noexcept {
                for (unsigned i = 0u; i < 6u; ++i)
                    bars[i] = {};
                has_msix = false;
                has_msix_pba = false;
                msix_phys_count = 0u;
                msix_table_bar = 0u;
                msix_table_off = 0u;
                msix_pba_bar = 0u;
                msix_pba_off = 0u;
            }

            /* Configure capability visibility; if msix_cap != 0 && !has_msix, unlink MSI-X from Guest cap list. */
            void configure_caps(uint8_t msi_cap_off, uint8_t msix_cap_off, bool msi_is_64bit, bool msix_usable,
                                const pt_host_cfg_ops &ops, uint8_t pm_cap_off = 0u) noexcept;

            [[nodiscard]] syle_pci_pt_bar_view bar_view(unsigned idx) const noexcept;
            [[nodiscard]] bool bar_placement_valid(unsigned idx, uint64_t guest_base, uint64_t host_base,
                                                   uint64_t size, bool wide) const noexcept;

            [[nodiscard]] pt_guest_state snapshot_guest_state(uint16_t bdf) const noexcept;
            void apply_guest_state(const pt_guest_state &st, const pt_host_cfg_ops &ops) noexcept;

            [[nodiscard]] uint64_t compute_msix_unmasked_mask(uint32_t irq_count) const noexcept;
            [[nodiscard]] bool is_msi_active() const noexcept;
            [[nodiscard]] bool resolve_guest_irq(uint32_t local_irq, uint64_t &out_addr,
                                                 uint32_t &out_data) const noexcept;

            [[nodiscard]] io_status handle_bar_mmio(uint64_t gpa, uint8_t width, bool write, uint64_t &val,
                                                    const pt_host_cfg_ops &ops) noexcept;
            [[nodiscard]] bool handle_cfg_rw(unsigned reg_off, uint8_t width, bool write, uint64_t &val,
                                             const pt_host_cfg_ops &ops) noexcept;

        private:
            friend class pt_bar_routes;
            // The per-VM aperture gate is not shared across VMs. Claim here
            // before touching the descriptor, release only after finish.
            pt_bar_routes *_bar_owner{};
    };

}  // namespace syle

#endif /* SYLE_VM_DEVICES_PT_DEVICE_HPP */
