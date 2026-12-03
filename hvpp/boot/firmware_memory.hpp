#pragma once
#include "../hv/hvmem.hpp"
#include "firmware_memory_api.h"

namespace syle::boot {
    // Boot adapter owns image preparation and the stable legacy firmware inventory.
    class firmware_memory_owner final {
        public:
            firmware_memory_owner(firmware_memory &, const fwm_cpp_lifecycle_ops &) noexcept;
            static bool accepts(const firmware_memory &) noexcept;

            bool owns(const firmware_memory *record) const noexcept {
                return &_record == record;
            }

            bool matches(const fwm_cpp_lifecycle_ops &) const noexcept;

            bool bind_provider(const void *provider) noexcept {
                return _coord.bind_provider(provider);
            }

            bool detached() const noexcept {
                return _coord.can_release();
            }

            bool open(const sg_memory_ops &, const void *, size_t, const void *, size_t, unsigned) noexcept;
            bool warm_reset(const uint8_t *, size_t) noexcept;

            bool publish() noexcept {
                return _physical.publish();
            }

            bool try_close() noexcept {
                return _physical.try_close();
            }

            bool retain() noexcept {
                return _physical.retain();
            }

            bool can_reset(bool retained) const noexcept {
                return _physical.can_reset(retained);
            }

            bool closed() const noexcept {
                return _physical.closed();
            }

            fwm_cpp_info query() const noexcept;

        private:
            firmware_memory &_record;
            fwm_cpp_lifecycle_ops _ops;
            mem_coord _coord;
            hvmem _physical;
    };
}  // namespace syle::boot
