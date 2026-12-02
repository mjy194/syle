#ifndef SYLE_FIRMWARE_MANAGED_H
#define SYLE_FIRMWARE_MANAGED_H
#include <stdbool.h>
/* Serialized management CPU registration; leaves HV disabled. The caller
 * invokes hv_enable after installation and before admitting VM operations.
 * No VM allocation or entry until CREATE/START. Boot payload and firmware
 * remain kernel-selected; the registered context has static lifetime. */
bool firmware_managed_install(void);
#endif
