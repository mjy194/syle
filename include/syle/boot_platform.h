#ifndef SYLE_BOOT_PLATFORM_H
#define SYLE_BOOT_PLATFORM_H
#include <stddef.h>

#define SYLE_BOOT_CONFIG_LIMIT 4096u
#define SYLE_BOOT_TITLE_LIMIT 80u

enum syle_boot_mode {
    SYLE_BOOT_NORMAL = 0,
    SYLE_BOOT_DIAGNOSTIC = 1
};
#define SYLE_BOOT_ENTRY_LIMIT 9u
#define SYLE_BOOT_ID_LIMIT 31u
#define SYLE_BOOT_PATH_LIMIT 127u
struct syle_boot_entry {
    char id[SYLE_BOOT_ID_LIMIT + 1];
    char title[SYLE_BOOT_TITLE_LIMIT + 1];
    char kernel[SYLE_BOOT_PATH_LIMIT + 1];
    char payload[SYLE_BOOT_PATH_LIMIT + 1];
    enum syle_boot_mode mode;
};
struct syle_boot_config {
    unsigned count, selected;
    struct syle_boot_entry entries[SYLE_BOOT_ENTRY_LIMIT];
    enum syle_boot_mode mode;
    unsigned timeout_seconds;
    unsigned restart_host;
    unsigned host_cpus; /* zero selects all available logical CPUs */
    char title[SYLE_BOOT_TITLE_LIMIT + 1];
};
/* Firmware adapter valid only during syle_boot_run, before kernel handoff.
 * No callback or context pointer belongs in the runtime boot_info protocol.
 * read_config: 0 found, 1 missing, negative I/O/oversize/error. Returns raw
 * bytes, not a C string. select_entry returns the index of the chosen entry.
 * launch: synchronous, does not return on success; negative on pre-handoff
 * failure. Once boot services exit, it must never return to this function.
 */
struct syle_boot_platform {
    void *context;
    void (*log)(void *, const char *);
    int (*read_config)(void *, char *, size_t capacity, size_t *size);
    unsigned (*select_entry)(void *, const struct syle_boot_config *);
    int (*launch)(void *, const struct syle_boot_config *);
};
void syle_boot_defaults(struct syle_boot_config *);
/* Strict parser: all-or-nothing; output is unchanged on failure. */
int syle_boot_parse(const char *, size_t, struct syle_boot_config *);
int syle_boot_run(const struct syle_boot_platform *);
#endif
