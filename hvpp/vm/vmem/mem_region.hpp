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
            bool (*page_at)(const void *ctx, uint64_t handle, size_t page_index, uint64_t &out_hpa) noexcept {};
            uint64_t page_handle{};

            [[nodiscard]] bool resolve_page(uint64_t offset, uint64_t &out_hpa) const noexcept {
                if (kind == backing_kind::contiguous) {
                    out_hpa = hpa + (offset & ~UINT64_C(4095));
                    return true;
                }
                if (kind == backing_kind::pages) {
                    if (page_at)
                        return (offset & 4095u) == 0u &&
                               page_at(context, page_handle, static_cast<size_t>(offset / 4096u), out_hpa) &&
                               out_hpa != 0u;
                    if (resolve)
                        return resolve(context, offset & ~UINT64_C(4095), &out_hpa);
                }
                return false;
            }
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
