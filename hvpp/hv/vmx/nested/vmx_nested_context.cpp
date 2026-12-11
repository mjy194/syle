#include "../../abi/nested_ops.h"
#include "vmx_nested_context.h"

extern "C" {

uint64_t syle_nested_context_page(const struct nested_l1_context *ctx) {
    return ctx ? ctx->cpu.page : 0u;
}

unsigned syle_nested_context_index(const struct nested_l1_context *base,
                                   const struct nested_l1_context *cur) {
    if (!base || !cur || cur < base)
        return ~0u;
    return static_cast<unsigned>(cur - base);
}

bool syle_nested_context_take_pause_backoff(struct nested_l1_context *base, unsigned id) {
#if NESTED_L1_CPUS > 2
    if (!base || !base[id].pause_backoff)
        return false;
    --base[id].pause_backoff;
    return true;
#else
    (void)base;
    (void)id;
    return false;
#endif
}

bool syle_nested_context_is_suspended(const struct nested_l1_context *base, unsigned id) {
    return base && base[id].entry.suspended;
}

}  // extern "C"
