#include "../include/syle/boot_loader.h"

int syle_read_bounded(void *context,
        int (*read)(void *, void *, size_t *), void *buffer,
        size_t capacity, size_t *used) {
    size_t bytes = capacity;
    if (read(context, buffer, &bytes) || bytes > capacity) return -1;
    unsigned char extra;
    size_t n = 1;
    if (read(context, &extra, &n) || n) return -1;
    *used = bytes;
    return 0;
}

int syle_exit_services(const struct syle_exit_ops *ops,
                                     struct syle_exit_result *r) {
    *r = (struct syle_exit_result){0};
    unsigned growth = 0;
    for (;;) {
        r->bytes = r->capacity;
        r->status = ops->map(ops->context, r->map, &r->bytes, &r->key,
                             &r->stride, &r->version);
        if (r->status == SYLE_FW_SMALL && !r->attempted) {
            if (growth++ == 3 || r->stride < 40 || r->stride > SYLE_MAP_MAX / 32 ||
                r->bytes <= r->capacity || r->bytes > SYLE_MAP_MAX - 32 * r->stride)
                break;
            size_t capacity = r->bytes + 32 * r->stride;
            void *next = NULL;
            if (ops->allocate(ops->context, capacity, &next) || !next) {
                r->status = SYLE_FW_ERROR;
                break;
            }
            if (r->map) ops->release(ops->context, r->map);
            r->map = next;
            r->capacity = capacity;
            continue;
        }
        if (r->status != SYLE_FW_OK) break;
        if (!r->map || !r->bytes || r->bytes > r->capacity || r->stride < 40 ||
            r->stride > r->bytes || r->stride % 8 || r->bytes % r->stride || r->version != 1) {
            r->status = SYLE_FW_ERROR;
            break;
        }
        ++r->attempted;
        r->status = ops->exit(ops->context, r->key);
        if (r->status == SYLE_FW_OK) { r->exited = 1; return 0; }
        if (r->status != SYLE_FW_STALE || r->attempted == 3) break;
    }
    /* Before EBS, normal cleanup is safe. After EBS, retain everything and
     * require the caller to halt using hardware-only diagnostics. */
    if (!r->attempted && r->map) {
        ops->release(ops->context, r->map);
        r->map = NULL;
        r->capacity = 0;
    }
    return -1;
}
