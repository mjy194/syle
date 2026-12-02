#ifndef SYLE_HV_H
#define SYLE_HV_H
#include <stdbool.h>
#include <stdint.h>
#include "guest_control.h"

/* Serialized management CPU entry. Enabling admits VM operations; CPU VMX
 * resources are acquired by the execution backend when a VM is prepared.
 * Disable drains and releases the VM, retaining failed cleanup for retry.
 * Bootstrap and later enable requests use the same instance lifecycle. */
int64_t hv_enable(void);
int64_t hv_disable(void);
bool hv_management_powered_off(void);
int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument);
int64_t hv_management_exit(void);
#endif
