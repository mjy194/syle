#include "menu.h"

unsigned efi_menu_select(const struct efi_menu_io *io, const struct syle_boot_config *config) {
    io->log(io->context,
           "\n\n============================================================\n"
           "                         BOOT MENU\n"
           "============================================================\n\n  ");
    io->log(io->context, config->title);
    for (unsigned i = 0; i < config->count; ++i) {
        char label[] = "\n  [1]  ";
        label[4] = (char)('1' + i);
        io->log(io->context, label);
        io->log(io->context, config->entries[i].title);
    }
    io->log(io->context, "\n\n  Select a number, or Enter for the default.\n  Default: ");
    io->log(io->context, config->entries[config->selected].id);
    io->log(io->context, "; timeout seconds: ");
    char seconds[3];
    if (config->timeout_seconds >= 10) {
        seconds[0] = (char)('0' + config->timeout_seconds / 10);
        seconds[1] = (char)('0' + config->timeout_seconds % 10);
        seconds[2] = 0;
    } else {
        seconds[0] = (char)('0' + config->timeout_seconds);
        seconds[1] = 0;
    }
    io->log(io->context, seconds);
    io->log(io->context, "\n\n============================================================\n\n");
    /* No timer/interrupt dependency in boot policy. Firmware adapter provides
     * bounded 100 ms stalls. No input protocol means immediate default. */
    unsigned ticks = config->timeout_seconds * 10;
    while (ticks) {
        int key = io->poll_key(io->context);
        if (key < 0) {
            io->log(io->context, "BOOT.INPUT_UNAVAILABLE: automatic default\n");
            break;
        }
        if (key >= '1' && (unsigned)(key - '1') < config->count) {
            return (unsigned)(key - '1');
        }
        if (key == '\r' || key == '\n') break;
        io->stall_ms(io->context, 100);
        --ticks;
    }
    return config->selected;
}
