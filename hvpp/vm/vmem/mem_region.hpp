#pragma once
#include <stddef.h>
#include <stdint.h>

namespace syle {
    enum class region_kind { ram, rom, mmio, reserved };
    enum class backing_kind { contiguous, pages, trapped };

    struct memory_backing {
            backing_kind kind{backing_kind::trapped};
            uint64_t hpa{};
            void *context{};
            // Borrowed immutable page inventory, indexed by byte offset in this region.
            bool (*resolve)(void *, uint64_t offset, uint64_t *hpa){};
            unsigned (*cache_type)(void *, uint64_t offset){};
    };

    struct mem_region {
            uint64_t gpa{}, size{};
            region_kind kind{region_kind::ram};
            unsigned permissions{}, memory_type{6};
            memory_backing backing{};
            bool large_pages{true};
    };

    struct region_slot {
            mem_region region{};
            bool occupied{}, failed{};
    };
}  // namespace syle
