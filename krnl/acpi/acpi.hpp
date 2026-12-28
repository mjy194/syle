#ifndef SYLE_KRNL_ACPI_INTERNAL_HPP
#define SYLE_KRNL_ACPI_INTERNAL_HPP

#include <cstddef>
#include <cstdint>

#include "../../include/syle/boot.h"

namespace krnl::acpi {

    inline constexpr uint32_t kMaxApics = 128u;
    inline constexpr uint32_t kMaxDrhds = 8u;
    inline constexpr uint32_t kMaxRmrrs = 16u;
    inline constexpr uint32_t kMaxScopes = 32u;
    inline constexpr uint32_t kMaxScopePath = 8u;
    inline constexpr uint32_t kMaxMcfgs = 8u;

    using read_fn = bool (*)(void *ctx, uint64_t pa, void *dst, size_t len) noexcept;
    using cfg_rd32_fn = uint32_t (*)(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept;

    struct madt_info final {
        bool valid{};
        uint64_t lapic_base{};
        uint32_t cnt{};
        uint32_t apic_ids[kMaxApics]{};
    };

    struct dmar_scope final {
        uint8_t type{};       // 1 = PCI Endpoint, 2 = PCI Sub-hierarchy
        uint8_t start_bus{};
        uint8_t path_len{};
        uint8_t path_dev[kMaxScopePath]{};
        uint8_t path_fn[kMaxScopePath]{};
    };

    struct drhd_unit final {
        uint64_t base{};
        uint16_t seg{};
        bool include_all{};
        uint32_t scope_cnt{};
        dmar_scope scopes[kMaxScopes]{};
    };

    struct rmrr_entry final {
        uint64_t base{};
        uint64_t limit{};
        uint16_t seg{};
        uint32_t scope_cnt{};
        dmar_scope scopes[kMaxScopes]{};
    };

    struct dmar_info final {
        bool valid{};
        uint8_t host_addr_width{};
        uint8_t flags{};
        uint32_t drhd_cnt{};
        drhd_unit drhds[kMaxDrhds]{};
        uint32_t rmrr_cnt{};
        rmrr_entry rmrrs[kMaxRmrrs]{};
    };

    struct mcfg_seg final {
        uint64_t base{};
        uint16_t seg{};
        uint8_t bus_start{};
        uint8_t bus_end{};
    };

    struct mcfg_info final {
        bool valid{};
        uint32_t cnt{};
        mcfg_seg segs[kMaxMcfgs]{};
    };

    struct fadt_info final {
        bool valid{};
        uint32_t pm_tmr_blk{};
        uint8_t pm_tmr_len{};
        uint32_t flags{};
        uint64_t reset_reg{};
        uint8_t reset_val{};
        uint8_t reset_space{};
    };

    struct hpet_info final {
        bool valid{};
        uint64_t base{};
        uint16_t min_tick{};
        uint8_t num{};
    };

    // Parse & cache physical ACPI tables strictly inside krnl (.bss).
    [[nodiscard]] bool init(const syle_boot_info &boot) noexcept;
    [[nodiscard]] bool init_raw(uint64_t rsdp_pa, read_fn reader = nullptr, void *ctx = nullptr) noexcept;
    void reset() noexcept;

    [[nodiscard]] bool ready() noexcept;
    [[nodiscard]] const madt_info &madt() noexcept;
    [[nodiscard]] const dmar_info &dmar() noexcept;
    [[nodiscard]] const mcfg_info &mcfg() noexcept;
    [[nodiscard]] const fadt_info &fadt() noexcept;
    [[nodiscard]] const hpet_info &hpet() noexcept;

    // Semantic queries derived from cached DMAR / MCFG tables.
    [[nodiscard]] bool has_rmrr(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t fn,
                                cfg_rd32_fn cfg_rd = nullptr) noexcept;
    [[nodiscard]] uint64_t find_drhd(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t fn,
                                     cfg_rd32_fn cfg_rd = nullptr) noexcept;
    [[nodiscard]] uint64_t ecam_base(uint16_t seg, uint8_t bus) noexcept;

}  // namespace krnl::acpi

#endif /* SYLE_KRNL_ACPI_INTERNAL_HPP */
