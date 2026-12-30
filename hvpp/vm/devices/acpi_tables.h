#ifndef SYLE_VM_DEVICES_ACPI_TABLES_H
#define SYLE_VM_DEVICES_ACPI_TABLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

#define SYLE_ACPI_WIN_TABLES_CAPACITY 8192u
#define SYLE_ACPI_WIN_LOADER_BYTES 1280u
#define SYLE_ACPI_WIN_DIRECTORY_BYTES (4u + 3u * 64u)

        /* Construct complete ACPI tables (FACS, DSDT, HPET, FADT, MADT, CPU SSDT),
         * OVMF etc/table-loader commands, and fw_cfg directory directly in C++20 without iasl or Python. */
        bool syle_acpi_build_full_fwcfg(uint32_t cpu_count, uint8_t *out_tables, size_t tables_cap,
                                        uint32_t *out_tables_size, uint8_t *out_loader, size_t loader_cap,
                                        uint8_t *out_directory, size_t dir_cap);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>

#include "../plat_conf.h"
#include <syle/kernel_limits.h>

    namespace syle::vm_devices {

        struct acpi_table_layout {
                uint32_t facs_offset{};
                uint32_t dsdt_offset{};
                uint32_t dsdt_bytes{};
                uint32_t hpet_offset{};
                uint32_t fadt_offset{};
                uint32_t madt_offset{};
                uint32_t madt_bytes{};
                uint32_t ssdt_offset{};
                uint32_t ssdt_bytes{};
                uint32_t total_bytes{};
        };

        /* Minimal freestanding AML bytecode writer (zero heap, fixed caller buffer). */
        class aml_writer final {
            public:
                aml_writer(uint8_t *buf, size_t cap) noexcept : _buf(buf), _cap(cap) {}

                [[nodiscard]] size_t size() const noexcept {
                    return _len;
                }

                [[nodiscard]] bool ok() const noexcept {
                    return !_overflow;
                }

                [[nodiscard]] const uint8_t *data() const noexcept {
                    return _buf;
                }

                void emit_u8(uint8_t v) noexcept;
                void emit_u16(uint16_t v) noexcept;
                void emit_u32(uint32_t v) noexcept;
                void emit_u64(uint64_t v) noexcept;
                void emit_bytes(const void *src, size_t n) noexcept;
                void emit_name_seg(const char seg[4]) noexcept;
                void emit_integer(uint32_t v) noexcept;
                void emit_string(const char *s) noexcept;
                void emit_eisa_id(const char id[7]) noexcept;
                void emit_pkg_length(size_t payload_len) noexcept;
                void emit_wrapped(uint8_t op, const uint8_t *payload, size_t len) noexcept;
                void emit_ext_wrapped(uint8_t op, const uint8_t *payload, size_t len) noexcept;

            private:
                uint8_t *_buf{};
                size_t _cap{};
                size_t _len{};
                bool _overflow{};
        };

        /* Direct freestanding C++20 ACPI table builder for Windows acpi.sys & OVMF fw_cfg. */
        class acpi_builder final {
            public:
                static constexpr uint32_t kMaxCpus = SYLE_MAX_CPUS;
                static_assert(kMaxCpus == SYLE_MAX_CPUS && kMaxCpus > 0u,
                              "acpi_builder::kMaxCpus must match SYLE_MAX_CPUS");
                static constexpr size_t kLoaderCommandBytes = 128u;
                static constexpr size_t kLoaderBytes = 10u * kLoaderCommandBytes;
                static constexpr size_t kDirectoryBytes = SYLE_ACPI_WIN_DIRECTORY_BYTES;

                [[nodiscard]] static uint8_t checksum(const uint8_t *data, size_t len) noexcept;

                /* Build Windows DSDT AML (_S5, COM1, KBD0, MOU0, PCI0 with _CRS & _PRT). */
                [[nodiscard]] static bool build_windows_dsdt(uint8_t *out, size_t cap, uint32_t &out_len) noexcept;

                /* Build CPU SSDT AML (Device(\_SB.C000..Cxxx) with ACPI0007 + _UID). */
                [[nodiscard]] static bool build_cpu_ssdt(uint32_t cpu_count, uint8_t *out, size_t cap,
                                                         uint32_t &out_len) noexcept;

                /* Assemble complete [64B ptrs][FACS][DSDT][HPET][FADT][MADT][SSDT] blob. */
                [[nodiscard]] static bool build_full_tables(const plat_conf &cfg, uint8_t *out_tables, size_t out_cap,
                                                            acpi_table_layout &out_layout) noexcept;

                /* Emit OVMF etc/table-loader commands and fw_cfg directory. */
                [[nodiscard]] static bool build_loader(const acpi_table_layout &layout, uint8_t *out_loader,
                                                       size_t out_cap) noexcept;
                [[nodiscard]] static bool build_directory(uint32_t tables_bytes, uint8_t *out_dir,
                                                          size_t out_cap) noexcept;
        };

    }  // namespace syle::vm_devices
}
#endif /* __cplusplus */

#endif /* SYLE_VM_DEVICES_ACPI_TABLES_H */
