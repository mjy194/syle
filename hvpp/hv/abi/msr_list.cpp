#include "msr_list.h"
extern "C" {
#include "../../../include/syle/host_memory.h"
}

namespace {
    alignas(4096) uint8_t msr_bitmap_page[4096];
    bool msr_bitmap_initialized;
}  // namespace

void syle::msr_bitmap_reset() noexcept { msr_bitmap_initialized = false; }

bool syle::msr_bitmap_ready() noexcept { return msr_bitmap_initialized; }

bool syle::msr_bitmap_enable(uint64_t primary_caps, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                             bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
    constexpr uint32_t control = 1u << 28;
    if (!(primary_caps & (static_cast<uint64_t>(control) << 32)))
        return true;
    if (!rd || !wr)
        return false;
    const uintptr_t page = reinterpret_cast<uintptr_t>(msr_bitmap_page);
    if (!msr_bitmap_initialized) {
        if (paging_phys_to_virt(page) != msr_bitmap_page || !paging_page_rw_wb(page))
            return false;
        for (unsigned i = 0; i < sizeof(msr_bitmap_page); ++i)
            msr_bitmap_page[i] = 255u;
        // FS/GS bases are switched by the VMCS, KERNEL_GS_BASE by the MSR lists.
        for (unsigned bit = 0x100u; bit <= 0x102u; ++bit) {
            msr_bitmap_page[1024u + bit / 8u] &= static_cast<uint8_t>(~(1u << (bit % 8u)));
            msr_bitmap_page[3072u + bit / 8u] &= static_cast<uint8_t>(~(1u << (bit % 8u)));
        }
    }
    uint64_t primary = 0;
    if (!rd(ctx, 0x4002u, &primary) || !wr(ctx, 0x2004u, page) || !wr(ctx, 0x4002u, primary | control))
        return false;
    msr_bitmap_initialized = true;
    return true;
}

bool syle::allow_native_pause(void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                              bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
    if (!rd || !wr)
        return false;
    uint64_t primary = 0;
    return rd(ctx, 0x4002u, &primary) && wr(ctx, 0x4002u, primary & ~(UINT64_C(1) << 30));
}

bool syle::msr_list_info(const syle_msr_list &state, uint64_t &guest_pa, uint64_t &host_pa) noexcept {
    if (!state.active)
        return false;
    guest_pa = state.page;
    host_pa = state.page + sizeof(state.active->guest);
    return true;
}

bool syle::msr_list_bind(syle_msr_list &state, const syle_msr_list_ops &ops) noexcept {
    if (!ops.alloc_page || !ops.map_page || !ops.write_vmcs)
        return false;
    if (!state.page)
        state.page = ops.alloc_page(ops.ctx);
    if (!state.page)
        return false;
    auto *list = static_cast<hv_msr_lists *>(ops.map_page(ops.ctx, state.page));
    if (!list)
        return false;
    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
        list->host[i] = list->guest[i] = hv_msr_slot{lvs_msr_ids[i], 0, 0};

    // Reprogram the exit-store, exit-load, and entry-load lists after reset.
    const uint64_t page = state.page;
    if (!ops.write_vmcs(ops.ctx, 0x2006, page) || !ops.write_vmcs(ops.ctx, 0x2008, page + sizeof(list->guest)) ||
        !ops.write_vmcs(ops.ctx, 0x200a, page) || !ops.write_vmcs(ops.ctx, 0x400e, LVS_MSR_COUNT) ||
        !ops.write_vmcs(ops.ctx, 0x4010, LVS_MSR_COUNT) || !ops.write_vmcs(ops.ctx, 0x4014, LVS_MSR_COUNT))
        return false;
    state.slice = 0;
    state.active = list;
    return true;
}

bool syle_msr_list_info(const syle_msr_list *state, uint64_t *guest_pa, uint64_t *host_pa) {
    return state && guest_pa && host_pa && syle::msr_list_info(*state, *guest_pa, *host_pa);
}

bool syle_msr_list_bind(syle_msr_list *state, const syle_msr_list_ops *ops) {
    return state && ops && syle::msr_list_bind(*state, *ops);
}

bool syle_msr_list_bind_cpu(syle_msr_list *lists, unsigned count, unsigned id, const syle_msr_list_ops *ops) {
    return id < count && syle_msr_list_bind(&lists[id], ops);
}

void syle_msr_bitmap_reset(void) { syle::msr_bitmap_reset(); }

bool syle_msr_bitmap_ready(void) { return syle::msr_bitmap_ready(); }

bool syle_msr_bitmap_enable(uint64_t primary_caps, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                            bool (*wr)(void *, uint32_t, uint64_t)) {
    return syle::msr_bitmap_enable(primary_caps, ctx, rd, wr);
}

bool syle::msr_list_release_all(syle_msr_list *lists, unsigned count, int (*free_page)(uint64_t)) noexcept {
    if (!lists || !free_page)
        return false;
    for (unsigned id = 0; id < count; ++id) {
        if (lists[id].page && !free_page(lists[id].page))
            return false;
        lists[id].page = 0;
        lists[id].active = nullptr;
    }
    return true;
}

bool syle_allow_native_pause(void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                             bool (*wr)(void *, uint32_t, uint64_t)) {
    return syle::allow_native_pause(ctx, rd, wr);
}

bool syle_msr_list_release_all(syle_msr_list *lists, unsigned count, int (*free_page)(uint64_t)) {
    return syle::msr_list_release_all(lists, count, free_page);
}
