#ifndef SYLE_HOST_BLOCK_H
#define SYLE_HOST_BLOCK_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Exclusive synchronous storage. Flush means stable backing in persistent
 * mode, and coherence in RAM for the binding lifetime in volatile mode.
 * A transport failure may follow partial I/O. No callback may reenter,
 * mutate queue metadata, or resume the guest. */
/* Optional contiguous transfer window owned exclusively by the backing store. */
#ifdef SYLE_WINDOWS_GUEST
#define VRW_BATCH_SECTORS 128u
#else
#define VRW_BATCH_SECTORS 16u
#endif
#ifndef SYLE_BLK_TYPES_DEFINED
#define SYLE_BLK_TYPES_DEFINED
struct vrw_batch {
 unsigned sectors;
 bool (*transfer)(void*,bool,uint64_t,unsigned,uint8_t*);
 uint8_t bytes[512*VRW_BATCH_SECTORS];
};
struct vrw_store {
 void *ctx;uint64_t sectors;
 bool (*read)(void*,uint64_t,uint8_t[512]);
 bool (*write)(void*,uint64_t,const uint8_t[512]);
 bool (*flush)(void*);
 struct vrw_batch *batch;
};
/* One serialized binding. Move the whole value for early-boot handoff and
 * clear the source; do not duplicate or alter an active binding. Callbacks
 * remain valid until close succeeds. Failed close retains the binding.
 * Driver probe/cache allocations remain kernel-owned even when bind fails;
 * closing a binding does not promise release of those long-lived pools. */
struct host_block_binding {
 struct vrw_store store;
 bool usb;
 bool (*close)(void); /* Host-owned callback; consumers use host_block_close. */
 bool (*service)(void (*work)(void*),void *context); /* Optional cooperative executor. */
 bool pending, servicing; /* Host-owned; never move a running binding. */
};
enum host_block_progress { HOST_BLOCK_REJECTED, HOST_BLOCK_PENDING, HOST_BLOCK_DONE };
struct host_block_controller { uint8_t bus,device,function; };
#endif /* SYLE_BLK_TYPES_DEFINED */
/* Submit work/context once; pass NULL/NULL to continue it. Work/context and all accessed
 * Guest memory must remain live until DONE. No reentry, parallel calls, guest
 * resume from work, or close while pending. DONE means callback completion,
 * not I/O success: work publishes its own result. REJECTED preserves the task.
 * Bindings without an executor reject this optional operation. */
enum host_block_progress host_block_service(struct host_block_binding *,void (*work)(void*),void *context);
bool host_block_bind(struct host_block_binding *);
/* Bind the configured platform storage, or fall back to probing KVM ATA when
 * no explicit platform transport is selected. */
bool host_block_bind_or_probe_ata(struct host_block_binding *);
/* Synchronous volatile bindings for secondary/tertiary multi-VM disks. */
bool host_second_disk_bind(struct host_block_binding *out);
bool host_third_disk_bind(struct host_block_binding *out);
/* Transfer a quiescent live binding into an unbound destination. Failure
 * changes neither object; success clears the source. No driver close/reopen. */
bool host_block_take(struct host_block_binding *destination,struct host_block_binding *source);
bool host_block_close(struct host_block_binding *);
/* Serialized management-context diagnostics. Reporting consumes completed
 * driver counters and writes to the host log; ticks labels the whole sample.
 * Unsupported bindings emit nothing / return false without modifying out. */
void host_block_report_cost(const struct host_block_binding *,uint64_t generation,uint64_t ticks);
bool host_block_write_commands(const struct host_block_binding *,uint64_t *out);
/* Append driver failure details; no I/O, close or task cancellation. */
void host_block_report_failure(const struct host_block_binding *);
/* Serialized with driver operations and passthrough discovery. A null
 * registration is a no-op; only an explicit clear drops the snapshot. */
void host_block_register_boot_controller(const struct host_block_controller *);
void host_block_clear_boot_controller(void);
/* Snapshot of the native boot-storage controller in PCI segment 0, retained
 * across binding transfers and close. False leaves output unchanged.
 * Reports the selected boot backend when known. This is not a complete PCI
 * ownership map. */
bool host_block_boot_controller(struct host_block_controller *);
#ifdef __cplusplus
}
#endif
#endif
