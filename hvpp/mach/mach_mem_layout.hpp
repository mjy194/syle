#ifndef SYLE_BOOT_FIRMWARE_MEMORY_LAYOUT_HPP
#define SYLE_BOOT_FIRMWARE_MEMORY_LAYOUT_HPP

#include <cstddef>
#include <cstdint>

#include "../vm/vmem/mem_region.hpp"

extern "C" {
#include "../../hv/firmware_memory.h"
}

namespace syle::mach::detail {

    struct memory_region_slice {
            uint64_t gpa{};
            uint64_t size{};
            const uint64_t *tokens{};
            region_kind kind{region_kind::ram};
            unsigned permissions{};
    };

    inline constexpr unsigned firmware_static_region_count = 4;
    inline constexpr unsigned firmware_mmio_bar_limit = FWM_MAX_MMIO_BARS;

    /* Platform-agnostic adapter hooks so firmware_mem_binding.cpp never touches firmware_memory fields directly. */
    struct platform_memory_ops {
            hv_ept_pages (*table_pages)(void *platform_ctx) noexcept {};
            unsigned (*leaf_type)(const void *platform_ctx, uint64_t gpa) noexcept {};
            size_t (*build_regions)(const void *platform_ctx, memory_region_slice *out, size_t cap) noexcept {};
            void (*publish_eptp)(void *platform_ctx, uint64_t eptp) noexcept {};
            void (*bind_address_space)(void *platform_ctx, void *binding_ctx,
                                       bool (*map_bar)(void *, unsigned, uint64_t, uint64_t, size_t,
                                                       const fwm_mmio_hole *, bool, bool),
                                       bool (*unmap_bar)(void *, unsigned), bool (*update_types)(void *)) noexcept {};
            bool (*get_bar)(const void *platform_ctx, unsigned slot, uint64_t &gpa, uint64_t &size) noexcept {};
            void (*set_bar)(void *platform_ctx, unsigned slot, uint64_t gpa, uint64_t hpa, size_t size,
                            bool large) noexcept {};
            void (*clear_bar)(void *platform_ctx, unsigned slot) noexcept {};
    };

    inline size_t build_firmware_region_plan(const firmware_memory &record, memory_region_slice *out,
                                             size_t cap) noexcept {
        if (!out || cap < firmware_static_region_count)
            return 0;
        out[0] = {0, FWM_RAM_SIZE, record.ram, region_kind::ram, 7};
        out[1] = {FWL_TOP, FWM_HIGH_BYTES, record.ram + FWM_RAM_SIZE / 4096, region_kind::ram, 7};
        out[2] = {record.layout.vars.base, record.layout.vars.size, record.flash, region_kind::rom, 1};
        out[3] = {record.layout.code.base, record.layout.code.size, record.flash + record.layout.vars.size / 4096,
                  region_kind::rom, 5};
        return firmware_static_region_count;
    }

    inline const platform_memory_ops &firmware_memory_ops() noexcept {
        static const platform_memory_ops ops{
            [](void *ctx) noexcept -> hv_ept_pages {
                return fwm_table_pages(static_cast<firmware_memory *>(ctx));
            },
            [](const void *ctx, uint64_t gpa) noexcept -> unsigned {
                return fwm_leaf_type(static_cast<const firmware_memory *>(ctx), gpa) >> 3;
            },
            [](const void *ctx, memory_region_slice *out, size_t cap) noexcept -> size_t {
                return build_firmware_region_plan(*static_cast<const firmware_memory *>(ctx), out, cap);
            },
            [](void *ctx, uint64_t eptp) noexcept {
                static_cast<firmware_memory *>(ctx)->eptp = eptp;
            },
            [](void *ctx, void *binding_ctx,
               bool (*map_bar)(void *, unsigned, uint64_t, uint64_t, size_t, const fwm_mmio_hole *, bool, bool),
               bool (*unmap_bar)(void *, unsigned), bool (*update_types)(void *)) noexcept {
                static_cast<firmware_memory *>(ctx)->address_space = {binding_ctx, map_bar, unmap_bar, update_types};
            },
            [](const void *ctx, unsigned slot, uint64_t &gpa, uint64_t &size) noexcept -> bool {
                const auto &bar = static_cast<const firmware_memory *>(ctx)->mmio_bars[slot];
                gpa = bar.gpa;
                size = bar.size;
                return size != 0;
            },
            [](void *ctx, unsigned slot, uint64_t gpa, uint64_t hpa, size_t size, bool large) noexcept {
                static_cast<firmware_memory *>(ctx)->mmio_bars[slot] = {gpa, hpa, size, large};
            },
            [](void *ctx, unsigned slot) noexcept {
                static_cast<firmware_memory *>(ctx)->mmio_bars[slot] = {};
            },
        };
        return ops;
    }

}  // namespace syle::mach::detail
#endif /* SYLE_BOOT_FIRMWARE_MEMORY_LAYOUT_HPP */
