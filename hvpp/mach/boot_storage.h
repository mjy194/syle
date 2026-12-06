#ifndef SYLE_MACH_BOOT_STORAGE_H
#define SYLE_MACH_BOOT_STORAGE_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct vfr;
bool syle_uefi_select_boot_storage(bool,struct vfr *,uint32_t *,uint16_t *,bool *,void (*)(const char *));
#ifdef __cplusplus
}
#endif
#endif
