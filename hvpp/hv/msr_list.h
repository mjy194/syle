#ifndef SYLE_HV_MSR_LIST_H
#define SYLE_HV_MSR_LIST_H

#include "cpu_abi.h"

#ifdef __cplusplus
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

#ifdef __cplusplus
}
#endif
#endif
