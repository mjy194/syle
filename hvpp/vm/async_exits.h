#ifndef SYLE_VM_ASYNC_EXITS_H
#define SYLE_VM_ASYNC_EXITS_H
#include "runtime_abi.h"
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vcpu_execution;
struct syle_async_exit_ops {
    bool disk, persistent, tpr, monitor;
    bool (*read)(void *, uint32_t, uint64_t *);
    bool (*write)(void *, uint32_t, uint64_t);
    bool (*peripheral_active)(void);
    void (*service_irq)(void);
};
enum vm_exit_action syle_async_exit(void *, void *, struct firmware_vcpu_execution *,
                                  const struct vm_exit_info *, uint32_t, const struct syle_async_exit_ops *);
enum lvs_result syle_firmware_enter_cpu(struct firmware_vcpu_execution *, struct syle_vm_handle,
                                       unsigned, unsigned, struct lvs_state *, const struct lvs_ops *,
                                       enum lvs_result (*)(void *,struct lvs_state *,const struct lvs_ops *), void *);
#ifdef __cplusplus
}
#endif
#endif
