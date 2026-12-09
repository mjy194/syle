#ifndef SYLE_FIRMWARE_GP_HISTORY_H
#define SYLE_FIRMWARE_GP_HISTORY_H
#include <stdint.h>
/* Strict firmware-probe admission, not VMCS event state. An admitted fault
 * records its RIP/address-space pair only after full injection commit.
 * Preserve across event completion; clear on stopped execution-domain rebuild. */
struct fbg_history {uint64_t rip[8],cr3[8];unsigned count;};
#endif
