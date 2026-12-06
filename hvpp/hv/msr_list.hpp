#pragma once
#include "msr_list.h"

namespace syle {
    bool msr_list_info(const syle_msr_list &, uint64_t &guest_pa, uint64_t &host_pa) noexcept;
    bool msr_list_bind(syle_msr_list &, const syle_msr_list_ops &) noexcept;
    void msr_bitmap_reset() noexcept;
    bool msr_bitmap_ready() noexcept;
    bool msr_bitmap_enable(uint64_t primary_caps, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                           bool (*wr)(void *, uint32_t, uint64_t)) noexcept;
    bool allow_native_pause(void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                            bool (*wr)(void *, uint32_t, uint64_t)) noexcept;
    bool msr_list_release_all(syle_msr_list *, unsigned count, int (*free_page)(uint64_t)) noexcept;
}
