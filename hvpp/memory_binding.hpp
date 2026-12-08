#ifndef SYLE_MEM_FIRMWARE_BINDING_HPP
#define SYLE_MEM_FIRMWARE_BINDING_HPP
#include "mach/mach_mem.hpp"
#include "hv/vmx/vmx_backend.hpp"
#include "mach/mach_mem_layout.hpp"
#include "vm/vmem/vmem.hpp"

struct fwm_mmio_hole;
struct lvs_state;

namespace syle {
    /* VMM composition over platform-supplied memory layout hooks. The VM borrows
     * only vmem; platform layout constants stay in boot/firmware_memory_layout.hpp. */
    struct memory_binding final {
            static constexpr unsigned max_static_regions = mach::detail::firmware_static_region_count;
            static constexpr unsigned max_mmio_bars = mach::detail::firmware_mmio_bar_limit;

            mach::detail::mach_mem _physical;
            ept _tables;
            region_slot _regions[512]{};
            vmem _logical;
            void *_platform_ctx;
            const mach::detail::platform_memory_ops &_platform;
            fwm_cpp_lifecycle_ops _ops;

            struct pages {
                    const void *platform_ctx{};
                    const mach::detail::platform_memory_ops *platform{};
                    const uint64_t *tokens{};
                    uint64_t gpa{}, size{};
            } _backends[max_static_regions]{};

            uint64_t _bar_bases[max_mmio_bars][5]{};
            unsigned _bar_counts[max_mmio_bars]{};
            bool _busy{}, _setup_failed{};

            memory_binding(firmware_memory &memory, const fwm_cpp_lifecycle_ops &ops,
                           const mach::detail::platform_memory_ops &platform = mach::detail::firmware_memory_ops()) noexcept
                : _physical(memory, ops),
                  _logical(make_ept_stage2_mmu(_tables), _regions, 512, ops.context),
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
                return !_busy && !_setup_failed && !_logical.failed() && _physical.can_reset(retained) &&
                       (retained || _logical.closed());
            }

            bool can_enter() const noexcept;

            bool closed() const noexcept {
                return !_busy && _logical.closed() && _physical.closed();
            }

            fwm_cpp_info query() const noexcept {
                auto info = _physical.query();
                if ((_setup_failed || _logical.failed()) &&
                    (info.phase == fwm_cpp_ready || info.phase == fwm_cpp_published || info.phase == fwm_cpp_retained))
                    info.phase = fwm_cpp_failed;
                return info;
            }

            bool map_bar(unsigned, uint64_t, uint64_t, size_t, const struct fwm_mmio_hole *, bool, bool) noexcept;
            bool unmap_bar(unsigned) noexcept;
    };
    class vmm;
    [[nodiscard]] bool close_vmm_cpu(vmm *root, unsigned id, ::lvs_state *bank) noexcept;
}  // namespace syle
#endif
