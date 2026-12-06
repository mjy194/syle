#ifndef SYLE_MACH_FIRMWARE_MEMORY_OWNER_H
#define SYLE_MACH_FIRMWARE_MEMORY_OWNER_H
#include "firmware_start.h"
struct fwm_cpp_lifecycle_ops;
struct lhcr_source;
#ifdef __cplusplus
extern "C" {
#endif
bool syle_firmware_work_idle(const struct firmware_vm *);
struct syle_firmware_reserve_ops {
 bool runtime_smp,nested,retain;
 unsigned vcpu_default,capacity,nested_capacity;
 const bool *resources_ready;
 const struct fwm_cpp_lifecycle_ops *memory;
 bool (*create_devices)(struct firmware_vm *);
 void (*fresh)(struct firmware_vm *);
 void (*display_reset)(void);
 uint64_t (*pages)(void);
};
bool syle_firmware_reserve(struct firmware_vm *,uint64_t,bool *,uint64_t *,const struct syle_firmware_reserve_ops *);
struct syle_firmware_activate_ops {
 bool (*prepare)(struct firmware_vm *);
 void (*failed)(void *);
 void (*report_aps)(const struct firmware_vm *);
 struct lhcr_source *clock;
 bool (*bind_dispatch)(struct firmware_vm *);
};
bool syle_firmware_activate(struct firmware_vm *,const struct syle_firmware_activate_ops *);
bool syle_firmware_clock_sample(void *,uint64_t *);
enum syle_firmware_release_phase {
 SYLE_FIRMWARE_RELEASE_BLOCKED, SYLE_FIRMWARE_RELEASE_IDLE, SYLE_FIRMWARE_RELEASE_READY,
};
struct syle_firmware_release_io {
 bool *warm;
 bool (*drain)(struct firmware_vm *);
 bool (*pt_active)(void);
 bool (*dma_active)(void);
 bool (*shutdown_pt)(void);
 bool (*store_close)(struct firmware_vm *);
 uint64_t (*pages)(void);
 void (*log)(const char *);
};
enum syle_firmware_release_phase syle_firmware_release_prepare(struct firmware_vm *,const struct syle_firmware_release_io *);
enum syle_firmware_release_phase syle_firmware_release_finish(struct firmware_vm *,const struct syle_firmware_release_io *);
#ifdef __cplusplus
}
#endif
#endif
