#ifndef SYLE_KRNL_DEVICES_BLK_INTERNAL_H
#define SYLE_KRNL_DEVICES_BLK_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef VRW_BATCH_SECTORS
#define VRW_BATCH_SECTORS 16u
#endif

#ifndef SYLE_BLK_TYPES_DEFINED
#define SYLE_BLK_TYPES_DEFINED
struct vrw_batch {
    unsigned sectors;
    bool (*transfer)(void *, bool, uint64_t, unsigned, uint8_t *);
    uint8_t bytes[512u * VRW_BATCH_SECTORS];
};

struct vrw_store {
    void *ctx;
    uint64_t sectors;
    bool (*read)(void *, uint64_t, uint8_t[512]);
    bool (*write)(void *, uint64_t, const uint8_t[512]);
    bool (*flush)(void *);
    struct vrw_batch *batch;
};

struct host_block_binding {
    struct vrw_store store;
    bool usb;
    bool (*close)(void);
    bool (*service)(void (*work)(void *), void *context);
    bool pending, servicing;
};

enum host_block_progress { HOST_BLOCK_REJECTED, HOST_BLOCK_PENDING, HOST_BLOCK_DONE };

struct host_block_controller {
    uint8_t bus, device, function;
};
#endif /* SYLE_BLK_TYPES_DEFINED */

enum host_block_progress host_block_service(struct host_block_binding *, void (*work)(void *), void *context);
bool host_block_bind(struct host_block_binding *);
bool host_block_bind_or_probe_ata(struct host_block_binding *);
bool host_block_take(struct host_block_binding *destination, struct host_block_binding *source);
bool host_block_close(struct host_block_binding *);
void host_block_report_cost(const struct host_block_binding *, uint64_t generation, uint64_t ticks);
bool host_block_write_commands(const struct host_block_binding *, uint64_t *out);
void host_block_report_failure(const struct host_block_binding *);
void host_block_register_boot_controller(const struct host_block_controller *);
void host_block_clear_boot_controller(void);
bool host_block_boot_controller(struct host_block_controller *);

#ifdef __cplusplus
}
#endif

#endif /* SYLE_KRNL_DEVICES_BLK_INTERNAL_H */
