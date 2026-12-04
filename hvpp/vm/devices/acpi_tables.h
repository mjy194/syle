#ifndef SYLE_VM_DEVICES_ACPI_TABLES_H
#define SYLE_VM_DEVICES_ACPI_TABLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

#define SYLE_ACPI_WIN_TABLES_CAPACITY 8192u
#define SYLE_ACPI_WIN_LOADER_BYTES 1024u
#define SYLE_ACPI_WIN_DIRECTORY_BYTES (4u + 3u * 64u)

    /* Construct complete Windows fw_cfg ACPI tables (FACS, DSDT, HPET, FADT, MADT, CPU SSDT),
     * OVMF etc/table-loader commands, and fw_cfg directory directly in C++20 without iasl or Python. */
    bool syle_acpi_build_windows_fwcfg(uint32_t cpu_count, uint8_t *out_tables, size_t tables_cap,
                                       uint32_t *out_tables_size, uint8_t *out_loader, size_t loader_cap,
                                       uint8_t *out_directory, size_t dir_cap);

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_VM_DEVICES_ACPI_TABLES_H */
