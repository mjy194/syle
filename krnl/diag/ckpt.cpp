#include "../../include/krnl/diag.hpp"
#include "../../include/krnl/dev.hpp"

#ifndef SYLE_DIAG_STANDALONE_TEST
#include "../../include/syle/host_log.h"
#endif

namespace krnl::diag::ckpt {

    namespace {
        constinit persist_fn g_save_hook{};
        constinit persist_fn g_flt_hook{};
    }  // namespace

    void bind(persist_fn save_fn, persist_fn flt_fn) noexcept {
        g_save_hook = save_fn;
        g_flt_hook = flt_fn;
    }

    bool save() noexcept {
        if (g_save_hook)
            return g_save_hook();
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL)
        return host_log_checkpoint();
#else
        return false;
#endif
    }

    bool save_flt() noexcept {
        if (g_flt_hook)
            return g_flt_hook();
#if !defined(SYLE_DIAG_STANDALONE_TEST) && defined(SYLE_KERNEL)
        return host_log_failure_checkpoint();
#else
        return false;
#endif
    }

}  // namespace krnl::diag::ckpt
