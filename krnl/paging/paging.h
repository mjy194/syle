#ifndef SYLE_PAGING_H
#define SYLE_PAGING_H
#include "../../include/syle/host_memory.h"
#include "../../include/syle/boot.h"
#ifdef __cplusplus
extern "C" {
#endif
void paging_init(const struct syle_boot_info *boot);
#ifdef __cplusplus
}
#endif
#endif
