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

#ifdef __cplusplus
    extern "C" {
#endif

    bool fwm_cpp_bind(struct firmware_memory *, const struct fwm_cpp_lifecycle_ops *);
    /* Fresh-domain ZERO is legal only after this check. It never clears a live or
     * failed owner. retained=true selects the separate warm-restart path. */
    bool fwm_cpp_can_reset(const struct firmware_memory *, bool retained);
    bool fwm_cpp_prepare(struct firmware_memory *, const struct sg_memory_ops *, const void *code, size_t code_size,
                         const void *vars, size_t vars_size, unsigned physical_bits);
    /* Call before exposing even a software/DMA borrow, not just before VM entry.
     * This is a conservative ownership marker, not hardware completion evidence. */
    bool fwm_cpp_publish(struct firmware_memory *);
    bool fwm_cpp_synchronize(struct firmware_memory *);
    bool fwm_cpp_can_enter(const struct firmware_memory *);
    bool fwm_cpp_release(struct firmware_memory *);
    bool fwm_cpp_retain(struct firmware_memory *);
    bool fwm_cpp_warm_reset(struct firmware_memory *, const uint8_t *, size_t);
    bool fwm_cpp_query(const struct firmware_memory *, struct fwm_cpp_info *);
#ifdef __cplusplus
    }
#endif

#endif
