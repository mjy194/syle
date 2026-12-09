#ifndef SYLE_VM_HPET_RUNTIME_H
#define SYLE_VM_HPET_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

#include "devices/hpet.h"
#include "../../hv/guest_mmio_mov.h"

struct fmm_memory;

struct syle_device_mov_exit {
    uint64_t rip, rsp, linear, physical, qualification, blocking, pending_debug, dr7;
    uint64_t ds_base, es_base, ss_base;
    uint32_t reason, entry_event, vectoring;
};

struct syle_hpet_pulse_io {
    void *ctx;
    bool (*ioapic_set_irq)(void *ctx, unsigned pin, bool high);
    bool (*pic_pulse3)(void *ctx);
};

struct syle_hpet_native_commit {
    const struct guest_mmio_mov *mov;
    uint64_t rflags;
    uint64_t blocking;
    uint64_t *gpr;
    struct hpet_access_guard *guard;
    void *wr_ctx;
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
};

bool syle_device_mov_decode_and_validate(bool vmcs_active, const struct syle_device_mov_exit *e, const uint64_t *g,
                                         struct guest_mmio_mov *mov, uint64_t base, unsigned max_width,
                                         const struct fmm_memory *m);

bool syle_hpet_pulse(struct hpet_delivery *d, const struct syle_hpet_pulse_io *io);

struct lhcr_source;
struct ioapic;
struct vm_device_state;
struct syle_hpet_clock_io {
    const struct lhcr_source *source;
    uint64_t epoch, reference;
    bool (*irq_line)(struct ioapic *, unsigned, bool);
    bool *observed;
};

bool syle_hpet_tick(struct hpet_device *, struct hpet_access_guard *, struct hpet_delivery *,
                    uint64_t now, void *ctx, bool (*pulse)(void *));
bool syle_hpet_timed_access(struct vm_device_state *, const struct syle_hpet_clock_io *,
                            unsigned off, unsigned width, bool write, uint64_t value,
                            void *ctx, bool (*commit)(void *, uint64_t));

bool syle_hpet_commit_native(void *context, uint64_t value);
/* Called inside the supplied, active HPET guard; publish a register load
 * only after architectural retirement and nested reentry both succeed. */
struct syle_hpet_nested_commit {
    const struct guest_mmio_mov *mov;
    uint64_t rflags;
    uint64_t blocking;
    uint64_t *gpr;
    struct hpet_access_guard *guard;
    void *wr_ctx;
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
    void *reentry_ctx;
    bool (*reentry_event)(void *ctx);
};
bool syle_hpet_commit_nested(void *context, uint64_t value);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vm_runtime {

    bool device_mov_decode_and_validate(bool vmcs_active, const syle_device_mov_exit &e, const uint64_t *g,
                                        guest_mmio_mov &mov, uint64_t base, unsigned max_width,
                                        const fmm_memory *m) noexcept;

    bool hpet_pulse(hpet_delivery &d, const syle_hpet_pulse_io &io) noexcept;

    bool hpet_commit_native(syle_hpet_native_commit &c, uint64_t value) noexcept;
    bool hpet_commit_nested(syle_hpet_nested_commit &c, uint64_t value) noexcept;

}  // namespace syle::vm_runtime
}
#endif /* __cplusplus */

#endif /* SYLE_VM_HPET_RUNTIME_H */
