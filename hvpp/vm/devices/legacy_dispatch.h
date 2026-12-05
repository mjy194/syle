#ifndef SYLE_VM_DEVICES_LEGACY_DISPATCH_H
#define SYLE_VM_DEVICES_LEGACY_DISPATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct lpd_domain;
    struct lp80_state;

    struct syle_legacy_dispatch {
            void *ctx;
            struct lpd_domain *isa;
            struct lp80_state *post;
            uint64_t *gpr;
            const bool *pic_active;
            size_t (*fetch)(void *, uint64_t, uint8_t[15]);
            bool (*scalar)(uint64_t, unsigned, const uint8_t *, unsigned);
            bool (*irq_identity)(void);
            bool (*clock_sync)(void *);
            bool (*tick)(void *);
            bool (*write)(void *, uint32_t, uint64_t);
            bool (*uart_outs)(void *, uint64_t *, uint64_t, uint64_t, unsigned);
            bool (*uart_io)(void *, uint64_t *, uint64_t, uint64_t, unsigned);
            bool (*pic_route)(void *, uint64_t, bool);
    };

    bool syle_legacy_dispatch_io(const struct syle_legacy_dispatch *, uint64_t primary_caps, bool intercept_db,
                                 uint64_t rip, uint64_t qualification, unsigned length, uint64_t flags);
#ifdef __cplusplus
}
#endif

#endif
