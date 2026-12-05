#include "host_pool_resources.hpp"

namespace {
    class context_scope final {
        const syle_host_pool_ops &_ops;

    public:
        explicit context_scope(const syle_host_pool_ops &ops) noexcept : _ops(ops) {
            _ops.enter(_ops.ctx);
        }

        ~context_scope() {
            _ops.leave(_ops.ctx);
        }

        context_scope(const context_scope &) = delete;
        context_scope &operator=(const context_scope &) = delete;
    };
}

int syle::host_pool_acquire_cpus(syle_host_pool_state &state, const syle_host_pool_ops &ops,
                                 unsigned cpu_count) noexcept {
    if (state.resources_started || !ops.enter || !ops.leave || !ops.allocated_pages ||
        !ops.reset_bsp_closed || !ops.bind_and_open_bsp || (cpu_count > 1 && !ops.acquire_ap))
        return 1;
    const context_scope scope(ops);
    state.baseline_pages = ops.allocated_pages(ops.ctx);
    state.resources_started = true;
    if (!ops.reset_bsp_closed(ops.ctx) || !ops.bind_and_open_bsp(ops.ctx))
        return 1;
    for (unsigned id = 1; id < cpu_count; ++id) {
        if (!ops.acquire_ap(ops.ctx, id))
            return 1;
    }
    state.resources_ready = true;
    return 0;
}

int syle::host_pool_release_cpus(syle_host_pool_state &state, const syle_host_pool_ops &ops,
                                 unsigned cpu_count) noexcept {
    if (!ops.enter || !ops.leave || !ops.allocated_pages || !ops.close_bsp ||
        (cpu_count > 1 && (!ops.ap_needs_close || !ops.close_ap)))
        return 1;
    const context_scope scope(ops);
    state.resources_ready = false;
    if (!state.resources_started)
        return 0;
    for (unsigned id = 1; id < cpu_count; ++id) {
        if (ops.ap_needs_close(ops.ctx, id) && !ops.close_ap(ops.ctx, id))
            return 1;
    }
    if (!ops.close_bsp(ops.ctx) || ops.allocated_pages(ops.ctx) != state.baseline_pages)
        return 1;
    state.resources_started = false;
    return 0;
}

int syle_host_pool_acquire_cpus(syle_host_pool_state *state, const syle_host_pool_ops *ops, unsigned count) {
    return state && ops ? syle::host_pool_acquire_cpus(*state, *ops, count) : 1;
}

int syle_host_pool_release_cpus(syle_host_pool_state *state, const syle_host_pool_ops *ops, unsigned count) {
    return state && ops ? syle::host_pool_release_cpus(*state, *ops, count) : 1;
}

int syle_host_pool_change_resources(const syle_host_pool_admission *admission, const void *ctx, bool acquire) {
    if (ctx != admission->owner || admission->owned || (!acquire && admission->host_dirty))
        return 1;
    return admission->cpu_resources(acquire, admission->memory, admission->native, false, admission->fatal);
}
