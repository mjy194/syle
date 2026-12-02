#ifndef SYLE_RING3_H
#define SYLE_RING3_H
#include "../include/syle/boot.h"
#include <stdbool.h>
__attribute__((noreturn)) void ring3_start(const struct syle_boot_info *boot);
#endif
