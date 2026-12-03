#pragma once
#include <cstdint>

#include "mem_coord.hpp"

namespace syle {
    enum class memory_phase : uint8_t {
        empty,
        opening,
        ready,
        published,
        retained,
        closing,
        closed,
        failed,
        quarantined
    };

    struct memory_status {
            memory_phase phase;
            uint64_t generation;
            bool published;
            const void *provider;
            const void *machine;
    };

    struct physical_backing_ops {
            void *context;
            bool (*empty)(void *);
            bool (*ready)(void *);
            bool (*quarantined)(void *);
            bool (*release)(void *);
    };

    // Owns one backing resource lifecycle. Providers retain partial allocations on failure.
    // No image format, address layout or guest policy is interpreted here.
    class hvmem final {
        public:
            hvmem(const physical_backing_ops &, mem_coord &) noexcept;
            ~hvmem() noexcept;
            hvmem(const hvmem &) = delete;
            hvmem &operator=(const hvmem &) = delete;
            bool open(bool (*prepare)(void *), void *context) noexcept;
            bool publish() noexcept;
            bool try_close() noexcept;
            bool retain() noexcept;
            bool reinitialize(bool (*prepare)(void *), void *context) noexcept;
            bool can_reset(bool retained) const noexcept;
            bool closed() const noexcept;
            memory_status query() const noexcept;

        private:
            physical_backing_ops _backing;
            mem_coord &_coord;
            memory_phase _phase{memory_phase::empty};
            uint64_t _generation{};
            bool _busy{};
    };
}  // namespace syle
