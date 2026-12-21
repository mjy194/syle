#ifndef SYLE_FIRMWARE_FWCFG_H
#define SYLE_FIRMWARE_FWCFG_H
#include <stdbool.h>
#include <stdint.h>

#include "acpi_tables.h"
#ifdef __cplusplus
extern "C" {
#endif

    /* Explicit ACPI table profile served over fw_cfg (decouples VM devices from Guest OS macros). */
    enum syle_acpi_profile {
        SYLE_ACPI_PROFILE_MINIMAL = 0,
        SYLE_ACPI_PROFILE_FULL_PC = 1,
    };

/* Minimal read-only legacy fw_cfg probe, NOT a complete QEMU platform.
 * Optional FFC_NO_KERNEL_BLOBS adds only LE32 zero size keys17/8/b/14,
 * declaring absent external setup/kernel/initrd/cmdline payloads, NOT a boot
 * image or file service. Data/address/unknown/DMA remain rejected. Default:
 * Six immutable built-in items; unknown keys STOP at caller, unlike QEMU zero streams; no file entries, e820, ACPI, DMA
 * or RAM access. Private model contains no host/GPA pointers. Zero-init then init. Owner stages or rolls back stream
 * position and GPR and publishes only after architectural commit; on partial commit failure it must fail-stop, not
 * retry against advanced cursor. */
#define FFC_MAX_CPUS 128u /* Physical xAPIC IDs 0 through 127. */
#define FFC_ACPI_BYTES(n) (16u + 44u + 8u * (n) + 56u)

    struct ffc_state {
            uint64_t cursor;
            uint16_t selector;
            uint8_t cpu_count_le[2];
            bool ready;
            enum syle_acpi_profile acpi_profile;
            uint8_t win_tables[SYLE_ACPI_WIN_TABLES_CAPACITY];
            uint8_t win_loader[SYLE_ACPI_WIN_LOADER_BYTES];
            uint32_t win_tables_size;
            uint8_t smp_directory[196], smp_tables[FFC_ACPI_BYTES(FFC_MAX_CPUS)];
    };

    /* Pass prepared memory.layout.ram.size and actual vCPU count, not unchecked
     * CPUID/firmware guesses. The ACPI file profile admits up to FFC_MAX_CPUS
     * vCPUs, and the legacy probe up to two. RAM must match the built profile. */
    unsigned ffc_windows_table_limit(const struct ffc_state *);
    bool ffc_init_profile(struct ffc_state *, uint64_t ram_size, unsigned cpu_count, enum syle_acpi_profile profile);
    /* Compatibility entry point selects the minimal profile. */
    bool ffc_init(struct ffc_state *, uint64_t ram_size, unsigned cpu_count);
    /* Selector OUT16 0x510 uses AX (little-endian IO operand); resets cursor.
     * Data IN8 0x511 preserves upper RAX and advances even for zero-filled tail.
     * Unknown/architecture/write-mode selectors, unsupported width/direction,
     * and DMA reject. This is intentionally stricter than QEMU's ignored writes.
     * False leaves state and RAX unchanged, including on cursor overflow.
     * State and RAX storage must be disjoint, trusted, serialized host objects. */
    bool ffc_io(struct ffc_state *, uint16_t port, unsigned width, bool input, uint64_t *rax);
    /* Non-string scalar VMX IO only. REP/string IO must use a separately reviewed
     * guest-memory transaction; this adapter deliberately rejects both. */
    bool ffc_exit(struct ffc_state *, uint64_t qualification, uint64_t *rax);
#ifdef __cplusplus
}
#endif
#endif
