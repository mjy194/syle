#ifndef SYLE_EFI_MENU_H
#define SYLE_EFI_MENU_H

#include "../../include/syle/boot_platform.h"

struct efi_menu_io {
    void *context;
    void (*log)(void *, const char *);
    int (*poll_key)(void *);
    void (*stall_ms)(void *, unsigned);
};

unsigned efi_menu_select(const struct efi_menu_io *io, const struct syle_boot_config *config);

#endif
