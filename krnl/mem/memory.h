#ifndef SYLE_MEMORY_H
#define SYLE_MEMORY_H
#include "../../include/syle/host_memory.h"
#include "../../include/syle/boot.h"
#define PMM_MAX_RANGES 4096u
#define PMM_MAX_DESCRIPTORS 1024u
#ifdef __cplusplus
extern "C" {
#endif
/* Bootstrap CPU only, interrupts disabled. Initialization is fail-closed;
 * reinitialization is refused while live. Input records must be readable. */
int pmm_init(const struct syle_boot_info *boot);
#ifdef __cplusplus
}
#endif
#endif
