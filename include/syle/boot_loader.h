#ifndef SYLE_BOOT_LOADER_H
#define SYLE_BOOT_LOADER_H
#include <stddef.h>
#include <stdint.h>

#define SYLE_KERNEL_MAX_FILE (5u * 1024u * 1024u)
struct syle_kernel_plan { uint64_t base, size, entry; };
struct syle_kernel_allocator {
    void *context;
    int (*reserve)(void *, uint64_t *, size_t, void **);
    void (*release)(void *, uint64_t, size_t);
};
/* Inspect and load a kernel into the range reserved by the firmware adapter.
 * Returns -1 for an invalid ELF, -2 for a reservation failure, -3 for a load failure. */
int syle_kernel_prepare(const void *file, size_t bytes,
        const struct syle_kernel_allocator *allocator, struct syle_kernel_plan *out);

/* Firmware-independent final-map transaction. Adapters normalize status only;
 * no output/allocations occur between a successful map read and EBS. */
enum syle_fw_status { SYLE_FW_OK, SYLE_FW_SMALL, SYLE_FW_STALE, SYLE_FW_ERROR };
struct syle_exit_ops {
    void *context;
    int (*map)(void *, void *, size_t *, size_t *, size_t *, uint32_t *);
    int (*allocate)(void *, size_t, void **);
    void (*release)(void *, void *);
    int (*exit)(void *, size_t);
};
struct syle_exit_result {
    void *map;
    size_t capacity, bytes, key, stride;
    uint32_t version;
    unsigned attempted, exited;
    int status;
};
#define SYLE_MAP_MAX (1024u * 1024u)
/* Three allocations and three EBS attempts. After the first EBS attempt,
 * only GetMemoryMap/ExitBootServices are permitted, even on failure. */
int syle_exit_services(const struct syle_exit_ops *ops,
                                     struct syle_exit_result *r);

/* Read an entire stream up to capacity. A short first read is accepted only
 * when the following read establishes EOF. Nonzero continuation is rejected,
 * never parsed as a silently truncated file. used is transactional. */
int syle_read_bounded(void *context,
        int (*read)(void *, void *, size_t *), void *buffer,
        size_t capacity, size_t *used);
#endif
