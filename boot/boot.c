#include "../include/syle/boot_platform.h"

int syle_boot_run(const struct syle_boot_platform *p) {
    if (!p || !p->log || !p->read_config || !p->select_entry || !p->launch) return -1;
    struct syle_boot_config config;
    char buffer[SYLE_BOOT_CONFIG_LIMIT];
    size_t size = 0;
    syle_boot_defaults(&config);
    p->log(p->context, "SYLE.BOOT_ENTRY\n");
    int status = p->read_config(p->context, buffer, sizeof buffer, &size);
    if (status == 1) p->log(p->context, "BOOT.CONFIG_MISSING: using defaults\n");
    else if (status != 0 || syle_boot_parse(buffer, size, &config) != 0) {
        syle_boot_defaults(&config);
        config.selected = 1; /* Built-in diagnostic entry. */
        config.timeout_seconds = 0;
        p->log(p->context, "BOOT.CONFIG_INVALID: diagnostic fallback\n");
    } else p->log(p->context, "BOOT.CONFIG_LOADED\n");
    config.selected = p->select_entry(p->context, &config);
    if (config.selected >= config.count) return -1;
    config.mode = config.entries[config.selected].mode;
    p->log(p->context, config.mode == SYLE_BOOT_NORMAL ?
           "BOOT.SELECTED=normal\n" : "BOOT.SELECTED=diagnostic\n");
    status = p->launch(p->context, &config);
    p->log(p->context, "BOOT.LAUNCH_FAILED\n");
    return status < 0 ? status : -1;
}
