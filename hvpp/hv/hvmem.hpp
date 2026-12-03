#ifndef SYLE_HV_MEM_HVMEM_HPP
#define SYLE_HV_MEM_HVMEM_HPP
#include "mem_coord.hpp"

namespace syle {
    class hvmem final {
        public:
            hvmem(firmware_memory &, mem_coord &) noexcept;
            ~hvmem() noexcept;
            hvmem(const hvmem &) = delete;
            hvmem &operator=(const hvmem &) = delete;
            hvmem(hvmem &&) = delete;
            hvmem &operator=(hvmem &&) = delete;

            static bool accepts(const firmware_memory &) noexcept;
            bool open(const sg_memory_ops &, const void *, size_t, const void *, size_t, unsigned) noexcept;
            bool publish() noexcept;
            bool try_close() noexcept;
            bool retain() noexcept;
            bool warm_reset(const uint8_t *, size_t) noexcept;
            bool can_reset(bool retained) const noexcept;
            bool closed() const noexcept;
            bool owns(const firmware_memory *) const noexcept;
            fwm_cpp_info query() const noexcept;

        private:
            firmware_memory &_record;
            mem_coord &_coord;
            fwm_cpp_phase _phase{fwm_cpp_empty};
            uint64_t _generation{};
            bool _busy{};
    };
}  // namespace syle
#endif
