#include "acpi.hpp"

#include "../../include/krnl/mem.hpp"

namespace krnl::acpi {

    namespace {

        constexpr uint32_t kTableLimit = 65536u;
        constexpr uint32_t kRootLimit = 256u;
        constexpr uint32_t kRecordLimit = 512u;
        constexpr uint64_t kPageSize = UINT64_C(4096);
        constexpr uint32_t kConventionalMemory = 7u;
        constexpr uint64_t kMemoryWriteBack = UINT64_C(8);
        constexpr uint64_t kMemoryProtected = UINT64_C(0x2000);

        struct cache_state final {
            bool ready{};
            madt_info madt{};
            dmar_info dmar{};
            mcfg_info mcfg{};
            fadt_info fadt{};
            hpet_info hpet{};
        };

        constinit cache_state g_acpi{};

        uint16_t u16(const uint8_t *p) noexcept {
            return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8u);
        }

        uint32_t u32(const uint8_t *p) noexcept {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8u) |
                   (static_cast<uint32_t>(p[2]) << 16u) | (static_cast<uint32_t>(p[3]) << 24u);
        }

        uint64_t u64(const uint8_t *p) noexcept {
            return static_cast<uint64_t>(u32(p)) | (static_cast<uint64_t>(u32(p + 4u)) << 32u);
        }

        bool eq_sig(const uint8_t *p, const char *sig, unsigned n) noexcept {
            for (unsigned i = 0u; i < n; ++i)
                if (p[i] != static_cast<uint8_t>(sig[i]))
                    return false;
            return true;
        }

        bool mem_read_phys(void *, uint64_t pa, void *dst, size_t len) noexcept {
            if (!dst || len == 0u || pa == 0u || pa > UINT64_MAX - (len - 1u))
                return false;
            auto *out = static_cast<uint8_t *>(dst);
            size_t copied = 0u;
            while (copied < len) {
                const uint64_t cur = pa + copied;
                const size_t left = static_cast<size_t>(kPageSize - (cur & (kPageSize - 1u)));
                const size_t chunk = (len - copied < left) ? (len - copied) : left;
                const auto v = krnl::mem::view(krnl::mem::hpa{cur});
                if (!v)
                    return false;
                const auto *in = reinterpret_cast<const uint8_t *>(v.get());
                for (size_t i = 0u; i < chunk; ++i)
                    out[copied + i] = in[i];
                copied += chunk;
            }
            return true;
        }

        struct boot_reader_ctx final {
            const syle_boot_info *boot{};
        };

        bool admitted_boot_range(const syle_boot_info &boot, uint64_t pa, size_t size) noexcept {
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
                const uint32_t type = u32(d);
                const uint64_t base = u64(d + 8u);
                const uint64_t pages = u64(d + 24u);
                const uint64_t attrs = u64(d + 32u);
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

        bool boot_read_phys(void *raw, uint64_t pa, void *dst, size_t len) noexcept {
            const auto *ctx = static_cast<const boot_reader_ctx *>(raw);
            if (!ctx || !ctx->boot || !admitted_boot_range(*ctx->boot, pa, len))
                return false;
            return mem_read_phys(nullptr, pa, dst, len);
        }

        struct reader_ops final {
            read_fn fn{};
            void *ctx{};

            bool read(uint64_t pa, void *dst, size_t len) const noexcept {
                return fn(ctx, pa, dst, len);
            }
        };

        bool checksum(const reader_ops &r, uint64_t pa, uint32_t size) noexcept {
            if (size == 0u || pa > UINT64_MAX - (size - 1u))
                return false;
            uint8_t buf[64]{};
            uint8_t sum = 0u;
            uint32_t off = 0u;
            while (off < size) {
                const uint32_t chunk = (size - off > sizeof(buf)) ? static_cast<uint32_t>(sizeof(buf)) : (size - off);
                if (!r.read(pa + off, buf, chunk))
                    return false;
                for (uint32_t i = 0u; i < chunk; ++i)
                    sum = static_cast<uint8_t>(sum + buf[i]);
                off += chunk;
            }
            return sum == 0u;
        }

        bool read_sdt(const reader_ops &r, uint64_t pa, uint8_t (&hdr)[36], uint32_t &size) noexcept {
            if (pa == 0u || !r.read(pa, hdr, sizeof(hdr)))
                return false;
            size = u32(hdr + 4u);
            return size >= sizeof(hdr) && size <= kTableLimit && checksum(r, pa, size);
        }

        void parse_madt(const reader_ops &r, uint64_t pa, uint32_t size, madt_info &out) noexcept {
            if (size < 44u)
                return;
            uint8_t entry[16]{};
            if (!r.read(pa + 36u, entry, 8u))
                return;
            madt_info next{};
            next.lapic_base = u32(entry);
            bool override_seen = false;
            uint32_t records = 0u;
            for (uint32_t off = 44u; off < size;) {
                if (++records > kRecordLimit || size - off < 2u || !r.read(pa + off, entry, 2u))
                    return;
                const uint8_t type = entry[0];
                const uint8_t len = entry[1];
                const uint8_t min_len = (type == 0u) ? 8u : ((type == 5u) ? 12u : ((type == 9u) ? 16u : 2u));
                if (len < min_len || len > size - off || !r.read(pa + off, entry, min_len))
                    return;
                if (type == 0u || type == 9u) {
                    const uint32_t apic_id = (type == 0u) ? entry[3] : u32(entry + 4u);
                    const uint32_t flags = (type == 0u) ? u32(entry + 4u) : u32(entry + 8u);
                    if ((flags & 1u) != 0u) {
                        bool dup = false;
                        for (uint32_t i = 0u; i < next.cnt; ++i)
                            if (next.apic_ids[i] == apic_id)
                                dup = true;
                        if (dup)
                            return;
                        if (next.cnt < kMaxApics)
                            next.apic_ids[next.cnt++] = apic_id;
                    }
                } else if (type == 5u) {
                    if (override_seen || entry[2] != 0u || entry[3] != 0u)
                        return;
                    override_seen = true;
                    next.lapic_base = u64(entry + 4u);
                }
                off += len;
            }
            if (next.cnt == 0u || next.lapic_base == 0u || (next.lapic_base & (kPageSize - 1u)) != 0u ||
                next.lapic_base >= (UINT64_C(1) << 52u))
                return;
            next.valid = true;
            out = next;
        }

        bool parse_scope(const reader_ops &r, uint64_t pa, uint8_t len, dmar_scope &out) noexcept {
            if (len < 8u || (len & 1u) != 0u)
                return false;
            const uint8_t path_pairs = static_cast<uint8_t>((len - 6u) / 2u);
            if (path_pairs == 0u || path_pairs > kMaxScopePath)
                return false;
            uint8_t buf[6u + kMaxScopePath * 2u]{};
            if (!r.read(pa, buf, len))
                return false;
            if (buf[0] != 1u && buf[0] != 2u)
                return false;
            out = {};
            out.type = buf[0];
            out.start_bus = buf[5];
            out.path_len = path_pairs;
            for (uint8_t i = 0u; i < path_pairs; ++i) {
                out.path_dev[i] = buf[6u + i * 2u];
                out.path_fn[i] = buf[6u + i * 2u + 1u];
            }
            return true;
        }

        void parse_dmar(const reader_ops &r, uint64_t pa, uint32_t size, dmar_info &out) noexcept {
            if (size < 48u)
                return;
            uint8_t hdr_ext[12]{};
            if (!r.read(pa + 36u, hdr_ext, sizeof(hdr_ext)))
                return;
            dmar_info next{};
            next.host_addr_width = static_cast<uint8_t>(hdr_ext[0] + 1u);
            next.flags = hdr_ext[1];
            uint32_t records = 0u;
            for (uint32_t off = 48u; off + 4u <= size;) {
                if (++records > kRecordLimit)
                    return;
                uint8_t rhdr[24]{};
                if (!r.read(pa + off, rhdr, 4u))
                    return;
                const uint16_t type = u16(rhdr);
                const uint16_t slen = u16(rhdr + 2u);
                if (slen < 4u || slen > size - off)
                    return;
                if (type == 0u && slen >= 16u && next.drhd_cnt < kMaxDrhds) {
                    if (!r.read(pa + off, rhdr, 16u))
                        return;
                    auto &u = next.drhds[next.drhd_cnt];
                    u = {};
                    u.include_all = (rhdr[4] & 1u) != 0u;
                    u.seg = u16(rhdr + 6u);
                    u.base = u64(rhdr + 8u);
                    if (u.base != 0u && (u.base & 0xfffu) == 0u) {
                        for (uint32_t soff = 16u; soff + 2u <= slen;) {
                            uint8_t shdr[2]{};
                            if (!r.read(pa + off + soff, shdr, 2u))
                                return;
                            const uint8_t dlen = shdr[1];
                            if (dlen < 6u || dlen > slen - soff)
                                return;
                            if ((shdr[0] == 1u || shdr[0] == 2u) && u.scope_cnt < kMaxScopes) {
                                dmar_scope sc{};
                                if (parse_scope(r, pa + off + soff, dlen, sc))
                                    u.scopes[u.scope_cnt++] = sc;
                            }
                            soff += dlen;
                        }
                        ++next.drhd_cnt;
                    }
                } else if (type == 1u && slen >= 24u && next.rmrr_cnt < kMaxRmrrs) {
                    if (!r.read(pa + off, rhdr, 24u))
                        return;
                    auto &rm = next.rmrrs[next.rmrr_cnt];
                    rm = {};
                    rm.seg = u16(rhdr + 6u);
                    rm.base = u64(rhdr + 8u);
                    rm.limit = u64(rhdr + 16u);
                    for (uint32_t soff = 24u; soff + 2u <= slen;) {
                        uint8_t shdr[2]{};
                        if (!r.read(pa + off + soff, shdr, 2u))
                            return;
                        const uint8_t dlen = shdr[1];
                        if (dlen < 6u || dlen > slen - soff)
                            return;
                        if ((shdr[0] == 1u || shdr[0] == 2u) && rm.scope_cnt < kMaxScopes) {
                            dmar_scope sc{};
                            if (parse_scope(r, pa + off + soff, dlen, sc))
                                rm.scopes[rm.scope_cnt++] = sc;
                        }
                        soff += dlen;
                    }
                    ++next.rmrr_cnt;
                }
                off += slen;
            }
            next.valid = true;
            out = next;
        }

        void parse_mcfg(const reader_ops &r, uint64_t pa, uint32_t size, mcfg_info &out) noexcept {
            if (size < 44u || (size - 44u) % 16u != 0u)
                return;
            mcfg_info next{};
            for (uint32_t off = 44u; off + 16u <= size && next.cnt < kMaxMcfgs; off += 16u) {
                uint8_t rec[16]{};
                if (!r.read(pa + off, rec, sizeof(rec)))
                    return;
                const uint64_t base = u64(rec);
                const uint16_t seg = u16(rec + 8u);
                const uint8_t bstart = rec[10];
                const uint8_t bend = rec[11];
                if (base == 0u || (base & 0xfffffu) != 0u || bstart > bend)
                    continue;
                next.segs[next.cnt++] = {base, seg, bstart, bend};
            }
            if (next.cnt > 0u) {
                next.valid = true;
                out = next;
            }
        }

        void parse_fadt(const reader_ops &r, uint64_t pa, uint32_t size, fadt_info &out) noexcept {
            if (size < 116u)
                return;
            uint8_t body[96]{};
            const uint32_t need = (size >= 129u) ? 93u : 80u;
            if (!r.read(pa + 36u, body, need))
                return;
            fadt_info next{};
            next.pm_tmr_blk = u32(body + (76u - 36u));
            next.pm_tmr_len = body[91u - 36u];
            next.flags = u32(body + (112u - 36u));
            if (size >= 129u) {
                next.reset_space = body[116u - 36u];
                next.reset_reg = u64(body + (120u - 36u));
                next.reset_val = body[128u - 36u];
            }
            next.valid = true;
            out = next;
        }

        void parse_hpet(const reader_ops &r, uint64_t pa, uint32_t size, hpet_info &out) noexcept {
            if (size < 56u)
                return;
            uint8_t body[20]{};
            if (!r.read(pa + 36u, body, sizeof(body)))
                return;
            hpet_info next{};
            // GAS at offset 40 (body + 4): address_space(0), bit_width(1), bit_offset(2), access(3), addr(4..11)
            next.base = u64(body + 8u);
            next.num = body[16u];
            next.min_tick = u16(body + 17u);
            if (next.base != 0u) {
                next.valid = true;
                out = next;
            }
        }

        uint32_t default_cfg_rd32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
#ifdef SYLE_KERNEL
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                                  (static_cast<uint32_t>(dev & 31u) << 11u) |
                                  (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
            uint32_t val = 0xffffffffu;
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(static_cast<uint16_t>(0xcfcu)));
            return val;
#else
            (void)bus;
            (void)dev;
            (void)fn;
            (void)off;
            return 0xffffffffu;
#endif
        }

        bool scope_matches(const dmar_scope &sc, uint8_t bus, uint8_t dev, uint8_t fn,
                           cfg_rd32_fn cfg_rd) noexcept {
            if (sc.path_len == 0u || (sc.type != 1u && sc.type != 2u))
                return false;
            if (sc.path_len == 1u && sc.type == 1u && !cfg_rd) {
                return sc.start_bus == bus && sc.path_dev[0] == dev && sc.path_fn[0] == fn;
            }
            const auto rd = cfg_rd ? cfg_rd : default_cfg_rd32;
            uint8_t cur_bus = sc.start_bus;
            for (uint8_t i = 0u; i < sc.path_len; ++i) {
                const uint8_t d = sc.path_dev[i];
                const uint8_t f = sc.path_fn[i];
                if (d >= 32u || f >= 8u)
                    return false;
                const bool last = (i + 1u == sc.path_len);
                if (last && sc.type == 1u) {
                    if (cur_bus != bus || d != dev || f != fn)
                        return false;
                    return (rd(cur_bus, d, f, 0u) & 0xffffu) != 0xffffu;
                }
                if ((rd(cur_bus, d, f, 0u) & 0xffffu) == 0xffffu)
                    return false;
                if (((rd(cur_bus, d, f, 0x0cu) >> 16u) & 0x7fu) != 1u)
                    return false;
                const uint32_t buses = rd(cur_bus, d, f, 0x18u);
                const uint8_t sec = static_cast<uint8_t>(buses >> 8u);
                const uint8_t sub = static_cast<uint8_t>(buses >> 16u);
                if (sec == 0u || sec > sub || sec == cur_bus)
                    return false;
                if (last)
                    return bus >= sec && bus <= sub;
                cur_bus = sec;
            }
            return false;
        }

    }  // namespace

    void reset() noexcept {
        g_acpi = {};
    }

    bool init_raw(uint64_t rsdp_pa, read_fn reader, void *ctx) noexcept {
        if (rsdp_pa == 0u)
            return false;
        const reader_ops r{reader ? reader : mem_read_phys, reader ? ctx : nullptr};
        uint8_t rsdp[36]{};
        if (!r.read(rsdp_pa, rsdp, 20u) || !eq_sig(rsdp, "RSD PTR ", 8u) || !checksum(r, rsdp_pa, 20u))
            return false;
        uint64_t root_pa = u32(rsdp + 16u);
        bool xsdt = false;
        if (rsdp[15] != 0u) {
            if (rsdp[15] < 2u || !r.read(rsdp_pa, rsdp, sizeof(rsdp)))
                return false;
            const uint32_t rsdp_size = u32(rsdp + 20u);
            if (rsdp_size < sizeof(rsdp) || rsdp_size > 4096u || !checksum(r, rsdp_pa, rsdp_size))
                return false;
            const uint64_t xsdt_pa = u64(rsdp + 24u);
            if (xsdt_pa != 0u) {
                root_pa = xsdt_pa;
                xsdt = true;
            }
        }
        uint8_t root_hdr[36]{};
        uint32_t root_size = 0u;
        if (!read_sdt(r, root_pa, root_hdr, root_size) || !eq_sig(root_hdr, xsdt ? "XSDT" : "RSDT", 4u))
            return false;
        const uint32_t width = xsdt ? 8u : 4u;
        if ((root_size - 36u) % width != 0u || (root_size - 36u) / width > kRootLimit)
            return false;

        cache_state next{};
        uint8_t entry[8]{};
        for (uint32_t off = 36u; off < root_size; off += width) {
            if (!r.read(root_pa + off, entry, width))
                return false;
            const uint64_t tbl_pa = xsdt ? u64(entry) : static_cast<uint64_t>(u32(entry));
            if (tbl_pa == 0u)
                continue;
            uint8_t sig[4]{};
            if (!r.read(tbl_pa, sig, sizeof(sig)))
                continue;
            uint8_t thdr[36]{};
            uint32_t tsize = 0u;
            if (eq_sig(sig, "APIC", 4u) && !next.madt.valid) {
                if (read_sdt(r, tbl_pa, thdr, tsize))
                    parse_madt(r, tbl_pa, tsize, next.madt);
            } else if (eq_sig(sig, "DMAR", 4u) && !next.dmar.valid) {
                if (read_sdt(r, tbl_pa, thdr, tsize))
                    parse_dmar(r, tbl_pa, tsize, next.dmar);
            } else if (eq_sig(sig, "MCFG", 4u) && !next.mcfg.valid) {
                if (read_sdt(r, tbl_pa, thdr, tsize))
                    parse_mcfg(r, tbl_pa, tsize, next.mcfg);
            } else if (eq_sig(sig, "FACP", 4u) && !next.fadt.valid) {
                if (read_sdt(r, tbl_pa, thdr, tsize))
                    parse_fadt(r, tbl_pa, tsize, next.fadt);
            } else if (eq_sig(sig, "HPET", 4u) && !next.hpet.valid) {
                if (read_sdt(r, tbl_pa, thdr, tsize))
                    parse_hpet(r, tbl_pa, tsize, next.hpet);
            }
        }
        next.ready = true;
        g_acpi = next;
        return true;
    }

    bool init(const syle_boot_info &boot) noexcept {
        if (boot.magic != SYLE_BOOT_MAGIC || boot.version != SYLE_BOOT_VERSION || boot.size != sizeof(boot) ||
            boot.boot_services_exited != 1u || boot.reclaim_allowed != 0u || boot.descriptor_version != 1u ||
            boot.acpi_rsdp == 0u)
            return false;
        boot_reader_ctx ctx{&boot};
        return init_raw(boot.acpi_rsdp, boot_read_phys, &ctx);
    }

    bool ready() noexcept { return g_acpi.ready; }
    const madt_info &madt() noexcept { return g_acpi.madt; }
    const dmar_info &dmar() noexcept { return g_acpi.dmar; }
    const mcfg_info &mcfg() noexcept { return g_acpi.mcfg; }
    const fadt_info &fadt() noexcept { return g_acpi.fadt; }
    const hpet_info &hpet() noexcept { return g_acpi.hpet; }

    bool has_rmrr(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t fn, cfg_rd32_fn cfg_rd) noexcept {
        if (!g_acpi.ready || !g_acpi.dmar.valid)
            return false;
        for (uint32_t i = 0u; i < g_acpi.dmar.rmrr_cnt; ++i) {
            const auto &rm = g_acpi.dmar.rmrrs[i];
            if (rm.seg != seg)
                continue;
            for (uint32_t s = 0u; s < rm.scope_cnt; ++s) {
                if (scope_matches(rm.scopes[s], bus, dev, fn, cfg_rd))
                    return true;
            }
        }
        return false;
    }

    uint64_t find_drhd(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t fn, cfg_rd32_fn cfg_rd) noexcept {
        if (!g_acpi.ready || !g_acpi.dmar.valid)
            return 0u;
        if (has_rmrr(seg, bus, dev, fn, cfg_rd))
            return 0u;
        uint64_t fallback = 0u;
        for (uint32_t i = 0u; i < g_acpi.dmar.drhd_cnt; ++i) {
            const auto &u = g_acpi.dmar.drhds[i];
            if (u.seg != seg || u.base == 0u)
                continue;
            if (u.include_all && fallback == 0u)
                fallback = u.base;
            for (uint32_t s = 0u; s < u.scope_cnt; ++s) {
                if (scope_matches(u.scopes[s], bus, dev, fn, cfg_rd))
                    return u.base;
            }
        }
        return fallback;
    }

    uint64_t ecam_base(uint16_t seg, uint8_t bus) noexcept {
        if (!g_acpi.ready || !g_acpi.mcfg.valid)
            return 0u;
        for (uint32_t i = 0u; i < g_acpi.mcfg.cnt; ++i) {
            const auto &s = g_acpi.mcfg.segs[i];
            if (s.seg == seg && bus >= s.bus_start && bus <= s.bus_end)
                return s.base + (static_cast<uint64_t>(bus - s.bus_start) << 20u);
        }
        return 0u;
    }

}  // namespace krnl::acpi

extern "C" bool krnl_acpi_init(const struct syle_boot_info *boot) noexcept {
    return boot && krnl::acpi::init(*boot);
}
