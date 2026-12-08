#ifndef SYLE_BOOT_FIRMWARE_MEMORY_API_H
#define SYLE_BOOT_FIRMWARE_MEMORY_API_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct firmware_memory;
struct sg_memory_ops;

/* Transitional single-VM bridge. The C record never moves: existing paging,
 * device and nested adapters continue to borrow its original address. These
 * callbacks/context remain alive until the management instance drains. They
 * inspect the real stopped consumers and device bindings, not caller booleans.
 * can_retain must also prevent device DMA while retained RAM is reset. */
struct fwm_cpp_lifecycle_ops {
        void *context;
        bool (*can_release)(void *, const struct firmware_memory *);
        bool (*can_retain)(void *, const struct firmware_memory *);
        /* Controller holds execution exclusion through edits and synchronization.
         * invalidate waits for every CPU that could cache this root. */
        bool (*quiescent)(void *, const struct firmware_memory *);
        bool (*invalidate)(void *, const struct firmware_memory *, uint64_t eptp);
};

enum fwm_cpp_phase {
    fwm_cpp_empty,
    fwm_cpp_opening,
    fwm_cpp_ready,
    fwm_cpp_published,
    fwm_cpp_retained,
    fwm_cpp_closing,
    fwm_cpp_closed,
    fwm_cpp_failed,
    fwm_cpp_quarantined
};

struct fwm_cpp_info {
        enum fwm_cpp_phase phase;
        uint64_t generation;
        bool published;
        const void *hv_identity;
        const void *vm_identity;
};


#endif
