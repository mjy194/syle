#ifndef SYLE_VM_FIRMWARE_BURST_H
#define SYLE_VM_FIRMWARE_BURST_H
#include "run.h"
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vm;
struct firmware_vcpu_execution;
struct cpu_control_state;
struct syle_burst_entry_ops {
    bool (*admit)(const struct firmware_vcpu_execution *);
    enum lvs_result (*enter)(struct lvs_state *, const struct lvs_ops *);
    bool (*safe)(void);
    void (*fatal)(void);
    bool (*sync_paging)(struct cpu_control_state *);
    void (*readback)(void);
};
bool syle_nested_burst_eligible(enum lvs_result,uint32_t,uint64_t,uint64_t,uint64_t *,
                                bool (*)(uint32_t,uint64_t *),bool (*)(uint64_t));
bool syle_nested_burst_enter(struct firmware_vcpu_execution *,enum lvs_result *,const struct syle_burst_entry_ops *);
bool syle_clock_burst_enter(struct firmware_vm *,uint64_t,const struct syle_burst_entry_ops *);
bool syle_clock_burst_build(struct firmware_vm *,struct syle_vm_handle *,struct vm_burst_ops *,uint64_t **,
                             uint64_t *,const struct vm_burst_ops *);
#ifdef __cplusplus
}
#endif
#endif
