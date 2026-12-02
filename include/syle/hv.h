#ifndef SYLE_HV_H
#define SYLE_HV_H
#include <stdbool.h>
#include <stdint.h>
#include "guest_control.h"

/* Serialized management CPU entry. Enable acquires registered instance CPU
 * resources before admitting VM operations. Disable drains the VM and its
 * registered memory service before releasing those CPU resources. Failed
 * cleanup remains reachable for an explicit retry. The C ABI is implemented
 * by the C++ vmm/hv/vm owner; bootstrap and later calls use the same owner. */
#ifdef __cplusplus
extern "C" {
#endif
int64_t hv_enable(void);
int64_t hv_disable(void);
bool hv_management_powered_off(void);
int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument);
int64_t hv_management_exit(void);
#ifdef __cplusplus
}
#endif
#endif
