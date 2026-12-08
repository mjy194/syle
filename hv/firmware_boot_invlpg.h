#ifndef SYLE_FIRMWARE_BOOT_INVLPG_H
#define SYLE_FIRMWARE_BOOT_INVLPG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool fbinv_decode(const uint8_t*,size_t,unsigned,const uint64_t[16],uint64_t);
#ifdef __cplusplus
}
#endif
#endif
