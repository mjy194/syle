#ifndef SYLE_RING3_H
#define SYLE_RING3_H
#include "../../include/syle/boot.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
__attribute__((noreturn)) void ring3_start(const struct syle_boot_info *boot);
struct frame;
void ring3_syscall(struct frame *);
void ring3_fault(const struct frame *, uint64_t);
#ifdef __cplusplus
}
#endif
#endif
