#include "internal.hpp"
#include "../../include/krnl/mem.hpp"
#include "../../include/syle/host_memory.h"

namespace krnl::cpu {
    namespace {
        constexpr uint32_t kConventionalMemory = 7u;
        constexpr uint64_t kMemoryWriteBack = UINT64_C(8);
        constexpr uint64_t kMemoryProtected = UINT64_C(0x2000);
        constexpr uint32_t kTableLimit = 65536u;
        constexpr uint32_t kRootLimit = 256u;
        constexpr uint32_t kRecordLimit = 256u;
        constexpr uint64_t kPageSize = UINT64_C(4096);

        uint32_t load_u32(const uint8_t *p) noexcept {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8u) |
                   (static_cast<uint32_t>(p[2]) << 16u) | (static_cast<uint32_t>(p[3]) << 24u);
        }

        uint64_t load_u64(const uint8_t *p) noexcept {
            return static_cast<uint64_t>(load_u32(p)) | (static_cast<uint64_t>(load_u32(p + 4u)) << 32u);
        }

        bool has_signature(const uint8_t *p, const char *signature, unsigned length) noexcept {
            for (unsigned i = 0u; i < length; ++i)
                if (p[i] != static_cast<uint8_t>(signature[i]))
                    return false;
            return true;
        }

        bool admitted_physical_range(const syle_boot_info &boot, uint64_t pa, size_t size) noexcept {
            if (size == 0u || pa > UINT64_MAX - (size - 1u) || boot.descriptor_size < 40u || boot.memory_map == 0u ||
                boot.memory_map_bytes == 0u || boot.memory_map_bytes % boot.descriptor_size != 0u ||
                boot.memory_map_bytes > UINT64_MAX - boot.memory_map)
                return false;
            const auto map_view = krnl::mem::view(krnl::mem::hpa{boot.memory_map});
            if (!map_view)
                return false;
            const auto *map = reinterpret_cast<const uint8_t *>(map_view.get());
            const uint64_t count = boot.memory_map_bytes / boot.descriptor_size;
            for (uint64_t i = 0u; i < count; ++i) {
                const uint8_t *d = map + i * boot.descriptor_size;
                const uint32_t type = load_u32(d);
                const uint64_t base = load_u64(d + 8u);
                const uint64_t pages = load_u64(d + 24u);
                const uint64_t attrs = load_u64(d + 32u);
                if (!((type >= 1u && type <= kConventionalMemory) || type == 9u || type == 10u || type == 14u) ||
                    (attrs & kMemoryWriteBack) == 0u || (attrs & kMemoryProtected) != 0u ||
                    pages > UINT64_MAX / kPageSize || base > UINT64_MAX - pages * kPageSize)
                    continue;
                const uint64_t end = base + pages * kPageSize;
                if (pa >= base && pa <= end && size <= end - pa)
                    return true;
            }
            return false;
        }

        bool read_physical(const syle_boot_info &boot, uint64_t pa, void *destination, size_t size) noexcept {
            if (!destination || !admitted_physical_range(boot, pa, size))
                return false;
            auto *out = static_cast<uint8_t *>(destination);
            size_t copied = 0u;
            while (copied < size) {
                const uint64_t current = pa + copied;
                const size_t page_left = static_cast<size_t>(kPageSize - (current & (kPageSize - 1u)));
                const size_t chunk = (size - copied < page_left) ? size - copied : page_left;
                const auto view = krnl::mem::view(krnl::mem::hpa{current});
                if (!view)
                    return false;
                const auto *in = reinterpret_cast<const uint8_t *>(view.get());
                for (size_t i = 0u; i < chunk; ++i)
                    out[copied + i] = in[i];
                copied += chunk;
            }
            return true;
        }

        bool checksum(const syle_boot_info &boot, uint64_t pa, uint32_t size) noexcept {
            uint8_t chunk[64];
            uint8_t sum = 0u;
            uint32_t copied = 0u;
            if (size == 0u || pa > UINT64_MAX - (size - 1u))
                return false;
            while (copied < size) {
                const unsigned count = (size - copied > sizeof(chunk)) ? sizeof(chunk) : size - copied;
                if (!read_physical(boot, pa + copied, chunk, count))
                    return false;
                for (unsigned i = 0u; i < count; ++i)
                    sum = static_cast<uint8_t>(sum + chunk[i]);
                copied += count;
            }
            return sum == 0u;
        }

        bool read_sdt_header(const syle_boot_info &boot, uint64_t pa, uint8_t (&header)[36], uint32_t &size) noexcept {
            if (pa == 0u || !read_physical(boot, pa, header, sizeof(header)))
                return false;
            size = load_u32(header + 4u);
            return size >= sizeof(header) && size <= kTableLimit && checksum(boot, pa, size);
        }

        bool valid_lapic_base(uint64_t pa) noexcept {
            return pa != 0u && (pa & (kPageSize - 1u)) == 0u && pa < (UINT64_C(1) << 52u);
        }

        bool parse_madt(const syle_boot_info &boot, uint64_t pa, uint32_t size, uint32_t bsp_id,
                        uint32_t maximum_apic_id, topology &out) noexcept {
            uint8_t entry[16];
            if (size < 44u || !read_physical(boot, pa + 36u, entry, 8u))
                return false;
            uint64_t lapic = load_u32(entry);
            bool override_seen = false;
            bool bsp_seen = false;
            unsigned enabled_count = 0u;
            unsigned retained = 0u;
            unsigned records = 0u;
            for (uint32_t offset = 44u; offset < size;) {
                if (++records > kRecordLimit || size - offset < 2u || !read_physical(boot, pa + offset, entry, 2u))
                    return false;
                const unsigned type = entry[0];
                const unsigned length = entry[1];
                const unsigned minimum = (type == 0u) ? 8u : ((type == 5u) ? 12u : ((type == 9u) ? 16u : 2u));
                if (length < minimum || length > size - offset || !read_physical(boot, pa + offset, entry, minimum))
                    return false;
                if (type == 0u || type == 9u) {
                    const uint32_t apic_id = (type == 0u) ? entry[3] : load_u32(entry + 4u);
                    const uint32_t flags = (type == 0u) ? load_u32(entry + 4u) : load_u32(entry + 8u);
                    if ((flags & 1u) != 0u) {
                        bool duplicate = false;
                        if (apic_id == bsp_id) {
                            duplicate = bsp_seen;
                            bsp_seen = true;
                        } else if (apic_id <= maximum_apic_id) {
                            for (unsigned i = 0u; i < retained; ++i)
                                if (out.ap_ids[i] == apic_id)
                                    duplicate = true;
                            if (!duplicate && retained < HOST_AP_LIMIT)
                                out.ap_ids[retained++] = apic_id;
                        }
                        if (apic_id > maximum_apic_id || duplicate)
                            return false;
                        ++enabled_count;
                    }
                } else if (type == 5u) {
                    if (override_seen || entry[2] != 0u || entry[3] != 0u)
                        return false;
                    override_seen = true;
                    lapic = load_u64(entry + 4u);
                }
                offset += length;
            }
            if (!bsp_seen || enabled_count == 0u || !valid_lapic_base(lapic))
                return false;
            out.lapic_base = lapic;
            out.bsp_id = bsp_id;
            out.enabled_count = enabled_count;
            return true;
        }
    }  // namespace

    topology_result discover_topology(const syle_boot_info &boot, topology &out) noexcept {
        if (boot.magic != SYLE_BOOT_MAGIC || boot.version != SYLE_BOOT_VERSION || boot.size != sizeof(boot) ||
            boot.boot_services_exited != 1u || boot.reclaim_allowed != 0u || boot.descriptor_version != 1u)
            return topology_result::acpi;
        const uint64_t apic_base_value = apic_base();
        const uint64_t mode = apic_base_value & UINT64_C(0xd00);
        const bool x2apic = mode == UINT64_C(0xd00);
        if (mode != UINT64_C(0x900) && !x2apic)
            return topology_result::apic_mode;

        uint8_t rsdp[36]{};
        if (boot.acpi_rsdp == 0u || !read_physical(boot, boot.acpi_rsdp, rsdp, 20u) ||
            !has_signature(rsdp, "RSD PTR ", 8u) || !checksum(boot, boot.acpi_rsdp, 20u))
            return topology_result::acpi;
        uint64_t root = load_u32(rsdp + 16u);
        bool xsdt = false;
        if (rsdp[15] != 0u) {
            if (rsdp[15] < 2u || !read_physical(boot, boot.acpi_rsdp, rsdp, sizeof(rsdp)))
                return topology_result::acpi;
            const uint32_t rsdp_size = load_u32(rsdp + 20u);
            if (rsdp_size < sizeof(rsdp) || rsdp_size > 4096u || !checksum(boot, boot.acpi_rsdp, rsdp_size))
                return topology_result::acpi;
            const uint64_t xsdt_address = load_u64(rsdp + 24u);
            if (xsdt_address != 0u) {
                root = xsdt_address;
                xsdt = true;
            }
        }

        uint8_t header[36]{};
        uint32_t root_size = 0u;
        if (!read_sdt_header(boot, root, header, root_size) || !has_signature(header, xsdt ? "XSDT" : "RSDT", 4u))
            return topology_result::acpi;
        const unsigned width = xsdt ? 8u : 4u;
        if ((root_size - 36u) % width != 0u || (root_size - 36u) / width > kRootLimit)
            return topology_result::acpi;

        uint64_t madt = 0u;
        uint32_t madt_size = 0u;
        uint8_t entry[8]{};
        for (uint32_t offset = 36u; offset < root_size; offset += width) {
            if (!read_physical(boot, root + offset, entry, width))
                return topology_result::acpi;
            const uint64_t table = xsdt ? load_u64(entry) : load_u32(entry);
            uint8_t signature_bytes[4]{};
            if (table == 0u || !read_physical(boot, table, signature_bytes, sizeof(signature_bytes)) ||
                !has_signature(signature_bytes, "APIC", 4u))
                continue;
            uint32_t table_size = 0u;
            if (madt != 0u || !read_sdt_header(boot, table, header, table_size) || !has_signature(header, "APIC", 4u))
                return topology_result::acpi;
            madt = table;
            madt_size = table_size;
        }
        if (madt == 0u)
            return topology_result::acpi;

        topology next{};
        next.x2apic = x2apic;
        const uint32_t bsp_id = boot_id(x2apic);
        if (!parse_madt(boot, madt, madt_size, bsp_id, x2apic ? UINT32_MAX - 1u : 254u, next) ||
            next.lapic_base != (apic_base_value & UINT64_C(0xfffff000)))
            return topology_result::acpi;
        out = next;
        return topology_result::ok;
    }

}  // namespace krnl::cpu
