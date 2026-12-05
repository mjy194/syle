#include "msr_list.hpp"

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
