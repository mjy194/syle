#ifndef SYLE_MACH_FIRMWARE_MEM_BINDING_HPP
#define SYLE_MACH_FIRMWARE_MEM_BINDING_HPP

#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/vmem/vmem.hpp"
#include "mach_mem.hpp"
#include "mach_mem_layout.hpp"

struct fwm_mmio_hole;

namespace syle::mach {

    /* Machine-layer UEFI firmware memory assembly binding physical page hooks
     * (mach_mem) and stage-2 EPT tables to VM-owned vmem. */
    struct firmware_mem_binding final {
            static constexpr unsigned max_static_regions = detail::firmware_static_region_count;
            static constexpr unsigned max_mmio_bars = detail::firmware_mmio_bar_limit;

            detail::mach_mem _physical;
            ept _tables;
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
                  _logical(nullptr),
                  _platform_ctx(&memory),
                  _platform(platform),
                  _ops(ops) {}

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

            bool map_bar(unsigned, uint64_t, uint64_t, size_t, const struct fwm_mmio_hole *, bool, bool) noexcept;
            bool unmap_bar(unsigned) noexcept;
    };

}  // namespace syle::mach

#endif
