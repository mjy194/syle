#ifndef SYLE_HV_MSR_LIST_H
#define SYLE_HV_MSR_LIST_H

#include "cpu_abi.h"

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

struct syle_msr_list {
    uint64_t page, slice;
    struct hv_msr_lists *active;
};

struct syle_msr_list_ops {
    void *ctx;
    uint64_t (*alloc_page)(void *);
    void *(*map_page)(void *, uint64_t);
    bool (*write_vmcs)(void *, uint32_t, uint64_t);
};

bool syle_msr_list_info(const struct syle_msr_list *, uint64_t *guest_pa, uint64_t *host_pa);
/* Bind on the current VMCS. Retain any allocated page on failure; retry or retire it explicitly. */
bool syle_msr_list_bind(struct syle_msr_list *, const struct syle_msr_list_ops *);
bool syle_msr_list_bind_cpu(struct syle_msr_list *, unsigned count, unsigned id, const struct syle_msr_list_ops *);
enum lvs_result syle_msr_list_run_cpu(struct syle_msr_list *, unsigned count, unsigned id, uint64_t slice,
                                     struct lvs_state *, const struct lvs_ops *);
void syle_msr_bitmap_reset(void);
bool syle_msr_bitmap_ready(void);
bool syle_msr_bitmap_enable(uint64_t primary_caps, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                            bool (*wr)(void *, uint32_t, uint64_t));
bool syle_allow_native_pause(void *ctx, bool (*rd)(void *, uint32_t, uint64_t *),
                             bool (*wr)(void *, uint32_t, uint64_t));
bool syle_msr_list_release_all(struct syle_msr_list *, unsigned count, int (*free_page)(uint64_t));

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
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
}
#endif /* __cplusplus */

#endif
