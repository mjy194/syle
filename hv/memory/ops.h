#ifndef SYLE_HV_MEMORY_OPS_H
#define SYLE_HV_MEMORY_OPS_H
#include <stdbool.h>
#include <stdint.h>
/* Callback allocator is trusted, returns distinct owned physical pages. */
struct sg_memory_ops {
    void *context;
    uint64_t (*allocate)(void *);
    bool (*release)(void *, uint64_t);
    void *(*map)(void *, uint64_t);
    bool (*writeback)(void *, uint64_t);
};
#endif
