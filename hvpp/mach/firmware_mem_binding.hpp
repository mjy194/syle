#ifndef SYLE_MACH_FIRMWARE_MEM_BINDING_HPP
#define SYLE_MACH_FIRMWARE_MEM_BINDING_HPP

#include "../hv/hvmem.hpp"
#include "../support/object_slot.hpp"
#include "../vm/vmem/vmem.hpp"
#include <cstddef>
#include <cstdint>

#include "mach_mem.hpp"

extern "C" {
#include "../../hv/firmware_memory.h"
}

namespace syle {
    class vmm;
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

struct fwm_mmio_hole;

namespace syle::mach {

    /* Machine-layer UEFI firmware memory assembly binding physical page hooks
     * (mach_mem) and stage-2 EPT tables to VM-owned vmem. */
    struct firmware_mem_binding final {
            static constexpr unsigned max_static_regions = detail::firmware_static_region_count;
            static constexpr unsigned max_mmio_bars = detail::firmware_mmio_bar_limit;

            detail::mach_mem _physical;
            hvmem _stage2{};
            hv *_stage2_host{};
            hv_ept_pages _table_pages{};
            vmem *_logical{};
            void *_platform_ctx;
            const detail::platform_memory_ops &_platform;
            fwm_cpp_lifecycle_ops _ops;

            struct pages {
                    const void *platform_ctx{};
                    const detail::platform_memory_ops *platform{};
                    const uint64_t *tokens{};
                    uint64_t gpa{}, size{};
            } _backends[max_static_regions]{};

            uint64_t _bar_bases[max_mmio_bars][5]{};
            unsigned _bar_counts[max_mmio_bars]{};
            bool _busy{}, _setup_failed{};

            firmware_mem_binding(firmware_memory &memory, const fwm_cpp_lifecycle_ops &ops,
                                 const detail::platform_memory_ops &platform = detail::firmware_memory_ops()) noexcept
                : _physical(memory, ops),
                  _stage2(),
                  _stage2_host(nullptr),
                  _table_pages(),
                  _logical(nullptr),
                  _platform_ctx(&memory),
                  _platform(platform),
                  _ops(ops) {}

            ~firmware_mem_binding() noexcept = default;
            firmware_mem_binding(const firmware_mem_binding &) = delete;
            firmware_mem_binding &operator=(const firmware_mem_binding &) = delete;
            firmware_mem_binding(firmware_mem_binding &&) = delete;
            firmware_mem_binding &operator=(firmware_mem_binding &&) = delete;

            bool prepare(const sg_memory_ops &, const void *, size_t, const void *, size_t, unsigned) noexcept;
            bool publish() noexcept;
            bool synchronize() noexcept;
            bool close() noexcept;
            bool retain() noexcept;
            bool warm_reset(const uint8_t *, size_t) noexcept;

            bool can_reset(bool retained) const noexcept {
                return !_busy && !_setup_failed && _logical && !_logical->failed() && _physical.can_reset(retained) &&
                       (retained || _logical->closed());
            }

            bool can_enter() const noexcept;

            bool closed() const noexcept {
                return !_busy && (!_logical || _logical->closed()) && _physical.closed();
            }

            fwm_cpp_info query() const noexcept {
                auto info = _physical.query();
                if ((_setup_failed || (_logical && _logical->failed())) &&
                    (info.phase == fwm_cpp_ready || info.phase == fwm_cpp_published || info.phase == fwm_cpp_retained))
                    info.phase = fwm_cpp_failed;
                return info;
            }

            abi::hv_mmu_rc translate(uint64_t gpa, abi::hv_mmu_map &out) const noexcept;
            bool map_bar(unsigned, uint64_t, uint64_t, size_t, const struct fwm_mmio_hole *, bool, bool) noexcept;
            bool unmap_bar(unsigned) noexcept;
    };

    /* Machine-owned slot binding firmware_mem_binding to a VMM root via generic hooks.
     * Storage and teardown are private; destruction while borrowed by a VMM traps. */
    class firmware_mem_slot final {
        public:
            firmware_mem_slot() noexcept = default;
            ~firmware_mem_slot() noexcept {
                if (_bound)
                    __builtin_trap();
            }
            firmware_mem_slot(const firmware_mem_slot &) = delete;
            firmware_mem_slot &operator=(const firmware_mem_slot &) = delete;
            firmware_mem_slot(firmware_mem_slot &&) = delete;
            firmware_mem_slot &operator=(firmware_mem_slot &&) = delete;

            [[nodiscard]] bool bind(vmm &root, firmware_memory *memory,
                                    const fwm_cpp_lifecycle_ops *ops) noexcept;

            [[nodiscard]] firmware_mem_binding *find(const firmware_memory *memory) noexcept {
                auto *binding = _slot.get();
                return binding && binding->_physical.owns(memory) ? binding : nullptr;
            }

            [[nodiscard]] firmware_mem_binding *get() noexcept {
                return _slot.get();
            }

            [[nodiscard]] const firmware_mem_binding *get() const noexcept {
                return _slot.get();
            }

        private:
            static int drain(void *context);
            static void on_unbind(void *context) noexcept;
            static void on_destroy(void *context) noexcept;

            syle::detail::object_slot<firmware_mem_binding> _slot;
            bool _bound{};
    };

    [[nodiscard]] firmware_mem_binding *find_firmware_memory(const vmm &root,
                                                             const firmware_memory *memory) noexcept;

}  // namespace syle::mach

#endif
