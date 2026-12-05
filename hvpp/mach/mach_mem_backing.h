#ifndef SYLE_BOOT_FIRMWARE_MEMORY_BACKING_H
#define SYLE_BOOT_FIRMWARE_MEMORY_BACKING_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct firmware_memory;

/* Build-profile adapter, called on the existing stopped-owner path. */
void fwm_wipe_profile_extras(struct firmware_memory *memory);

/* Shared EPT operation; the C profile bridge controls its exposure. */
bool fwm_update_ram_types(struct firmware_memory *memory);

#ifdef __cplusplus
}
#endif
#endif
