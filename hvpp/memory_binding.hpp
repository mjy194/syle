#ifndef SYLE_MEM_FIRMWARE_BINDING_HPP
#define SYLE_MEM_FIRMWARE_BINDING_HPP
#include "hv/hvmem.hpp"
#include "vm/vmem/vmem.hpp"

struct fwm_mmio_hole;

namespace syle {
    /* VMM composition for the existing platform layout. The VM borrows only vmem;
     * image buffers, legacy allocation inventories and device layout stay here. */
    struct memory_binding final {
            mem_coord _coord;
            hvmem _physical;
            ept _tables;
            region_slot _regions[512]{};
            vmem _logical;
            firmware_memory &_record;
            fwm_cpp_lifecycle_ops _ops;

            struct pages {
                    firmware_memory *record{};
                    const uint64_t *tokens{};
                    uint64_t gpa{}, size{};
            } _backends[4]{};

            uint64_t _bar_bases[96][5]{};
            unsigned _bar_counts[96]{};
            bool _busy{}, _setup_failed{};

            memory_binding(firmware_memory &memory, const fwm_cpp_lifecycle_ops &ops) noexcept
                : _coord(ops),
                  _physical(memory, _coord),
                  _logical(_tables, _regions, 512, ops.context),
                  _record(memory),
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

            bool closed() const noexcept {
                return !_busy && _logical.closed() && _physical.closed();
            }

            bool map_bar(unsigned, uint64_t, uint64_t, size_t, const struct fwm_mmio_hole *, bool, bool) noexcept;
            bool unmap_bar(unsigned) noexcept;
    };
}  // namespace syle
#endif
