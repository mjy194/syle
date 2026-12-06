#include "core/firmware_vm_backing.h"

/* The last profile-shaped C layouts. Keep their allocation in the same
 * profile as legacy memory/table operations until those layouts are split. */
struct firmware_memory syle_uefi_profile_memory_bank;
struct firmware_vm_devices syle_uefi_profile_device_bank;
