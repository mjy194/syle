#include "acpi_tables.h"

namespace syle::vm_devices {

    namespace {

        void zero_bytes(uint8_t *dst, size_t n) noexcept {
            for (size_t i = 0; i < n; ++i)
                dst[i] = 0;
        }

        void copy_bytes(uint8_t *dst, const void *src, size_t n) noexcept {
            const auto *s = static_cast<const uint8_t *>(src);
            for (size_t i = 0; i < n; ++i)
                dst[i] = s[i];
        }

        void put_le16(uint8_t *p, uint16_t v) noexcept {
            p[0] = static_cast<uint8_t>(v & 0xffu);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xffu);
        }

        void put_le32(uint8_t *p, uint32_t v) noexcept {
            for (unsigned i = 0; i < 4u; ++i)
                p[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xffu);
        }

        void put_be16(uint8_t *p, uint16_t v) noexcept {
            p[0] = static_cast<uint8_t>((v >> 8) & 0xffu);
            p[1] = static_cast<uint8_t>(v & 0xffu);
        }

        void put_be32(uint8_t *p, uint32_t v) noexcept {
            p[0] = static_cast<uint8_t>((v >> 24) & 0xffu);
            p[1] = static_cast<uint8_t>((v >> 16) & 0xffu);
            p[2] = static_cast<uint8_t>((v >> 8) & 0xffu);
            p[3] = static_cast<uint8_t>(v & 0xffu);
        }

        void put_le64(uint8_t *p, uint64_t v) noexcept {
            for (unsigned i = 0; i < 8u; ++i)
                p[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xffu);
        }

        uint8_t hex_nibble(char c) noexcept {
            if (c >= '0' && c <= '9')
                return static_cast<uint8_t>(c - '0');
            if (c >= 'A' && c <= 'F')
                return static_cast<uint8_t>(10 + (c - 'A'));
            if (c >= 'a' && c <= 'f')
                return static_cast<uint8_t>(10 + (c - 'a'));
            return 0u;
        }

        char hex_char(unsigned v) noexcept {
            return static_cast<char>((v < 10u) ? ('0' + v) : ('A' + (v - 10u)));
        }

        void init_sdt_header(uint8_t *dst, const char sig[4], uint32_t length, uint8_t revision,
                             const char oem_table[8]) noexcept {
            zero_bytes(dst, 36u);
            copy_bytes(dst + 0, sig, 4u);
            put_le32(dst + 4, length);
            dst[8] = revision;
            dst[9] = 0;
            copy_bytes(dst + 10, "SYLE  ", 6u);
            copy_bytes(dst + 16, oem_table, 8u);
            put_le32(dst + 24, 1u);
            copy_bytes(dst + 28, "SYLE", 4u);
            put_le32(dst + 32, 1u);
        }

        void emit_loader_cmd(uint8_t *dst, uint32_t kind, const uint8_t *payload, size_t payload_len) noexcept {
            zero_bytes(dst, acpi_builder::kLoaderCommandBytes);
            put_le32(dst, kind);
            copy_bytes(dst + 4, payload, payload_len);
        }

        void emit_crs_buffer(aml_writer &dst, const uint8_t *res, size_t res_len) noexcept {
            uint8_t body[256]{};
            aml_writer bw(body, sizeof(body));
            bw.emit_integer(static_cast<uint32_t>(res_len + 2u));
            bw.emit_bytes(res, res_len);
            bw.emit_u8(0x79u);   // EndTag
            bw.emit_u8(0x00u);   // checksum (0 = ignored)
            dst.emit_u8(0x08u);  // NameOp
            dst.emit_name_seg("_CRS");
            dst.emit_wrapped(0x11u, bw.data(), bw.size());  // BufferOp
        }

        void emit_io16(aml_writer &w, uint16_t base, uint8_t len) noexcept {
            w.emit_u8(0x47u);  // IO descriptor (small, 7 bytes)
            w.emit_u8(0x01u);  // Decode16
            w.emit_u16(base);
            w.emit_u16(base);
            w.emit_u8(1u);
            w.emit_u8(len);
        }

        void emit_irq_no_flags(aml_writer &w, uint8_t irq) noexcept {
            w.emit_u8(0x22u);  // IRQ descriptor (small, 2 bytes, no flags)
            w.emit_u16(static_cast<uint16_t>(1u << irq));
        }

        void emit_word_bus(aml_writer &w, uint16_t min_bus, uint16_t max_bus, uint16_t len) noexcept {
            w.emit_u8(0x88u);  // Word Address Space Descriptor
            w.emit_u16(13u);
            w.emit_u8(0x02u);  // Bus Number Range
            w.emit_u8(0x0cu);  // MinFixed | MaxFixed | PosDecode
            w.emit_u8(0x00u);
            w.emit_u16(0u);
            w.emit_u16(min_bus);
            w.emit_u16(max_bus);
            w.emit_u16(0u);
            w.emit_u16(len);
        }

        void emit_dword_io(aml_writer &w, uint32_t min_io, uint32_t max_io, uint32_t len) noexcept {
            w.emit_u8(0x87u);  // DWord Address Space Descriptor
            w.emit_u16(23u);
            w.emit_u8(0x01u);  // I/O Range
            w.emit_u8(0x0cu);  // MinFixed | MaxFixed | PosDecode
            w.emit_u8(0x03u);  // EntireRange
            w.emit_u32(0u);
            w.emit_u32(min_io);
            w.emit_u32(max_io);
            w.emit_u32(0u);
            w.emit_u32(len);
        }

        void emit_dword_mem(aml_writer &w, uint32_t min_addr, uint32_t max_addr, uint32_t len) noexcept {
            w.emit_u8(0x87u);
            w.emit_u16(23u);
            w.emit_u8(0x00u);  // Memory Range
            w.emit_u8(0x0cu);  // MinFixed | MaxFixed | PosDecode
            w.emit_u8(0x01u);  // NonCacheable | ReadWrite
            w.emit_u32(0u);
            w.emit_u32(min_addr);
            w.emit_u32(max_addr);
            w.emit_u32(0u);
            w.emit_u32(len);
        }

        void emit_qword_mem(aml_writer &w, uint64_t min_addr, uint64_t max_addr, uint64_t len) noexcept {
            w.emit_u8(0x8au);  // QWord Address Space Descriptor
            w.emit_u16(43u);
            w.emit_u8(0x00u);  // Memory Range
            w.emit_u8(0x0cu);  // MinFixed | MaxFixed | PosDecode
            w.emit_u8(0x01u);  // NonCacheable | ReadWrite
            w.emit_u64(0u);
            w.emit_u64(min_addr);
            w.emit_u64(max_addr);
            w.emit_u64(0u);
            w.emit_u64(len);
        }

    }  // namespace

    void aml_writer::emit_u8(uint8_t v) noexcept {
        if (_len >= _cap) {
            _overflow = true;
            return;
        }
        _buf[_len++] = v;
    }

    void aml_writer::emit_u16(uint16_t v) noexcept {
        emit_u8(static_cast<uint8_t>(v & 0xffu));
        emit_u8(static_cast<uint8_t>((v >> 8) & 0xffu));
    }

    void aml_writer::emit_u32(uint32_t v) noexcept {
        for (unsigned i = 0; i < 4u; ++i)
            emit_u8(static_cast<uint8_t>((v >> (i * 8u)) & 0xffu));
    }

    void aml_writer::emit_u64(uint64_t v) noexcept {
        for (unsigned i = 0; i < 8u; ++i)
            emit_u8(static_cast<uint8_t>((v >> (i * 8u)) & 0xffu));
    }

    void aml_writer::emit_bytes(const void *src, size_t n) noexcept {
        const auto *s = static_cast<const uint8_t *>(src);
        for (size_t i = 0; i < n; ++i)
            emit_u8(s[i]);
    }

    void aml_writer::emit_name_seg(const char seg[4]) noexcept {
        emit_bytes(seg, 4u);
    }

    void aml_writer::emit_integer(uint32_t v) noexcept {
        if (v == 0u) {
            emit_u8(0x00u);
        } else if (v == 1u) {
            emit_u8(0x01u);
        } else if (v <= 0xffu) {
            emit_u8(0x0au);
            emit_u8(static_cast<uint8_t>(v));
        } else if (v <= 0xffffu) {
            emit_u8(0x0bu);
            emit_u16(static_cast<uint16_t>(v));
        } else {
            emit_u8(0x0cu);
            emit_u32(v);
        }
    }

    void aml_writer::emit_string(const char *s) noexcept {
        emit_u8(0x0du);
        while (*s)
            emit_u8(static_cast<uint8_t>(*s++));
        emit_u8(0x00u);
    }

    void aml_writer::emit_eisa_id(const char id[7]) noexcept {
        const uint8_t c0 = static_cast<uint8_t>(id[0] - '@');
        const uint8_t c1 = static_cast<uint8_t>(id[1] - '@');
        const uint8_t c2 = static_cast<uint8_t>(id[2] - '@');
        const uint8_t b0 = static_cast<uint8_t>((c0 << 2) | (c1 >> 3));
        const uint8_t b1 = static_cast<uint8_t>(((c1 & 7u) << 5) | c2);
        const uint8_t b2 = static_cast<uint8_t>((hex_nibble(id[3]) << 4) | hex_nibble(id[4]));
        const uint8_t b3 = static_cast<uint8_t>((hex_nibble(id[5]) << 4) | hex_nibble(id[6]));
        emit_u8(0x0cu);  // DWordPrefix
        emit_u8(b0);
        emit_u8(b1);
        emit_u8(b2);
        emit_u8(b3);
    }

    void aml_writer::emit_pkg_length(size_t payload_len) noexcept {
        if (payload_len + 1u < 64u) {
            emit_u8(static_cast<uint8_t>(payload_len + 1u));
        } else if (payload_len + 2u < 4096u) {
            const size_t total = payload_len + 2u;
            emit_u8(static_cast<uint8_t>(0x40u | (total & 0x0fu)));
            emit_u8(static_cast<uint8_t>((total >> 4) & 0xffu));
        } else {
            const size_t total = payload_len + 3u;
            emit_u8(static_cast<uint8_t>(0x80u | (total & 0x0fu)));
            emit_u8(static_cast<uint8_t>((total >> 4) & 0xffu));
            emit_u8(static_cast<uint8_t>((total >> 12) & 0xffu));
        }
    }

    void aml_writer::emit_wrapped(uint8_t op, const uint8_t *payload, size_t len) noexcept {
        emit_u8(op);
        emit_pkg_length(len);
        emit_bytes(payload, len);
    }

    void aml_writer::emit_ext_wrapped(uint8_t op, const uint8_t *payload, size_t len) noexcept {
        emit_u8(0x5bu);
        emit_u8(op);
        emit_pkg_length(len);
        emit_bytes(payload, len);
    }

    uint8_t acpi_builder::checksum(const uint8_t *data, size_t len) noexcept {
        uint8_t sum = 0;
        for (size_t i = 0; i < len; ++i)
            sum = static_cast<uint8_t>(sum + data[i]);
        return sum;
    }

    bool acpi_builder::build_windows_dsdt(uint8_t *out, size_t cap, uint32_t &out_len) noexcept {
        if (!out || cap < 64u)
            return false;

        aml_writer aml(out + 36u, cap - 36u);

        // Name (_S5_, Package (4) { Zero, Zero, Zero, Zero })
        {
            const uint8_t s5_pkg[5] = {4u, 0x00u, 0x00u, 0x00u, 0x00u};
            aml.emit_u8(0x08u);
            aml.emit_name_seg("_S5_");
            aml.emit_wrapped(0x12u, s5_pkg, sizeof(s5_pkg));
        }

        // Scope (\_SB_) { COM1, KBD0, MOU0, PCI0 }
        uint8_t sb_buf[512]{};
        aml_writer sb(sb_buf, sizeof(sb_buf));
        sb.emit_u8(0x5cu);  // '\'
        sb.emit_name_seg("_SB_");

        // Device (COM1)
        {
            uint8_t dev_buf[64]{};
            aml_writer d(dev_buf, sizeof(dev_buf));
            d.emit_name_seg("COM1");
            d.emit_u8(0x08u);
            d.emit_name_seg("_HID");
            d.emit_eisa_id("PNP0501");
            d.emit_u8(0x08u);
            d.emit_name_seg("_UID");
            d.emit_integer(1u);
            uint8_t crs_buf[32]{};
            aml_writer c(crs_buf, sizeof(crs_buf));
            emit_io16(c, 0x03f8u, 8u);
            emit_irq_no_flags(c, 4u);
            emit_crs_buffer(d, c.data(), c.size());
            sb.emit_ext_wrapped(0x82u, d.data(), d.size());
        }

        // Device (KBD0)
        {
            uint8_t dev_buf[64]{};
            aml_writer d(dev_buf, sizeof(dev_buf));
            d.emit_name_seg("KBD0");
            d.emit_u8(0x08u);
            d.emit_name_seg("_HID");
            d.emit_eisa_id("PNP0303");
            uint8_t crs_buf[32]{};
            aml_writer c(crs_buf, sizeof(crs_buf));
            emit_io16(c, 0x0060u, 1u);
            emit_io16(c, 0x0064u, 1u);
            emit_irq_no_flags(c, 1u);
            emit_crs_buffer(d, c.data(), c.size());
            sb.emit_ext_wrapped(0x82u, d.data(), d.size());
        }

        // Device (MOU0)
        {
            uint8_t dev_buf[64]{};
            aml_writer d(dev_buf, sizeof(dev_buf));
            d.emit_name_seg("MOU0");
            d.emit_u8(0x08u);
            d.emit_name_seg("_HID");
            d.emit_eisa_id("PNP0F13");
            uint8_t crs_buf[16]{};
            aml_writer c(crs_buf, sizeof(crs_buf));
            emit_irq_no_flags(c, 12u);
            emit_crs_buffer(d, c.data(), c.size());
            sb.emit_ext_wrapped(0x82u, d.data(), d.size());
        }

        // Device (PCI0)
        {
            uint8_t dev_buf[256]{};
            aml_writer d(dev_buf, sizeof(dev_buf));
            d.emit_name_seg("PCI0");
            d.emit_u8(0x08u);
            d.emit_name_seg("_HID");
            d.emit_eisa_id("PNP0A03");
            d.emit_u8(0x08u);
            d.emit_name_seg("_UID");
            d.emit_integer(0u);
            uint8_t crs_buf[160]{};
            aml_writer c(crs_buf, sizeof(crs_buf));
            emit_word_bus(c, 0u, 0u, 1u);
            emit_dword_io(c, 0xc000u, 0xdfffu, 0x2000u);
            emit_dword_mem(c, 0xc0000000u, 0xfebfffffu, 0x3ec00000u);
            emit_qword_mem(c, 0x800000000ULL, 0xfffffffffULL, 0x800000000ULL);
            emit_crs_buffer(d, c.data(), c.size());

            // Name (_PRT, Package () { Package () { 0x0003FFFF, 0, Zero, 5 } })
            uint8_t entry_buf[16]{};
            aml_writer pe(entry_buf, sizeof(entry_buf));
            pe.emit_u8(4u);
            pe.emit_integer(0x0003ffffu);
            pe.emit_integer(0u);
            pe.emit_integer(0u);
            pe.emit_integer(5u);

            uint8_t prt_buf[32]{};
            aml_writer prt(prt_buf, sizeof(prt_buf));
            prt.emit_u8(1u);
            prt.emit_wrapped(0x12u, pe.data(), pe.size());

            d.emit_u8(0x08u);
            d.emit_name_seg("_PRT");
            d.emit_wrapped(0x12u, prt.data(), prt.size());

            sb.emit_ext_wrapped(0x82u, d.data(), d.size());
        }

        if (!sb.ok())
            return false;
        aml.emit_wrapped(0x10u, sb.data(), sb.size());  // ScopeOp
        if (!aml.ok())
            return false;

        const uint32_t total = static_cast<uint32_t>(36u + aml.size());
        init_sdt_header(out, "DSDT", total, 2u, "WINGUEST");
        out[9] = static_cast<uint8_t>(0u - checksum(out, total));
        out_len = total;
        return true;
    }

    bool acpi_builder::build_cpu_ssdt(uint32_t cpu_count, uint8_t *out, size_t cap, uint32_t &out_len) noexcept {
        if (!out || cap < 36u || cpu_count == 0u || cpu_count > kMaxCpus)
            return false;

        aml_writer aml(out + 36u, cap - 36u);
        for (uint32_t i = 0; i < cpu_count; ++i) {
            uint8_t dev_buf[48]{};
            aml_writer d(dev_buf, sizeof(dev_buf));
            d.emit_u8(0x5cu);  // '\'
            d.emit_u8(0x2eu);  // DualNamePrefix
            d.emit_name_seg("_SB_");
            const char cname[4] = {'C', hex_char((i >> 8) & 0xfu), hex_char((i >> 4) & 0xfu), hex_char(i & 0xfu)};
            d.emit_name_seg(cname);
            d.emit_u8(0x08u);
            d.emit_name_seg("_HID");
            d.emit_string("ACPI0007");
            d.emit_u8(0x08u);
            d.emit_name_seg("_UID");
            d.emit_integer(i);
            if (!d.ok())
                return false;
            aml.emit_ext_wrapped(0x82u, d.data(), d.size());
        }
        if (!aml.ok())
            return false;

        const uint32_t total = static_cast<uint32_t>(36u + aml.size());
        init_sdt_header(out, "SSDT", total, 2u, "VCPUS   ");
        out[9] = static_cast<uint8_t>(0u - checksum(out, total));
        out_len = total;
        return true;
    }

    bool acpi_builder::build_full_tables(const plat_conf &cfg, uint8_t *out_tables, size_t out_cap,
                                         acpi_table_layout &out_layout) noexcept {
        if (!out_tables || !cfg.valid() || cfg.cpu_count == 0u || cfg.cpu_count > kMaxCpus || out_cap < 256u)
            return false;

        constexpr uint32_t kPtrBytes = 64u;
        constexpr uint32_t kFacsBytes = 64u;
        constexpr uint32_t kHpetBytes = 56u;
        constexpr uint32_t kFadtBytes = 244u;
        const uint32_t madt_bytes = 56u + 8u * cfg.cpu_count + 10u;

        const uint32_t facs_off = kPtrBytes;
        const uint32_t dsdt_off = facs_off + kFacsBytes;

        // 1. FACS (64-byte aligned)
        uint8_t *facs = out_tables + facs_off;
        zero_bytes(facs, kFacsBytes);
        copy_bytes(facs, "FACS", 4u);
        put_le32(facs + 4, kFacsBytes);

        // 2. DSDT
        uint32_t dsdt_bytes = 0;
        if (!build_windows_dsdt(out_tables + dsdt_off, out_cap - dsdt_off, dsdt_bytes))
            return false;

        const uint32_t hpet_off = dsdt_off + dsdt_bytes;
        const uint32_t fadt_off = hpet_off + kHpetBytes;
        const uint32_t madt_off = fadt_off + kFadtBytes;
        const uint32_t ssdt_off = madt_off + madt_bytes;
        if (ssdt_off >= out_cap)
            return false;

        // 3. HPET
        uint8_t *hpet = out_tables + hpet_off;
        zero_bytes(hpet, kHpetBytes);
        init_sdt_header(hpet, "HPET", kHpetBytes, 1u, "WINGUEST");
        /* ACPI HPET's Event Timer Block ID is a 32-bit field; period_fs is exposed
         * by the MMIO General Capabilities register, not by this ACPI structure. */
        put_le32(hpet + 36, static_cast<uint32_t>(cfg.hpet_capabilities));
        hpet[40] = 0u;   // System memory address space
        hpet[41] = 64u;  // Register bit width
        hpet[42] = 0u;   // Register bit offset
        hpet[43] = 0u;   // Access size: unspecified
        put_le64(hpet + 44, cfg.hpet_base);
        put_le16(hpet + 53, cfg.hpet_minimum_tick);
        hpet[9] = static_cast<uint8_t>(0u - checksum(hpet, kHpetBytes));

        // 4. FADT (FACP rev 3)
        uint8_t *fadt = out_tables + fadt_off;
        zero_bytes(fadt, kFadtBytes);
        init_sdt_header(fadt, "FACP", kFadtBytes, 3u, "WINGUEST");
        put_le32(fadt + 36, facs_off);
        put_le32(fadt + 40, dsdt_off);
        put_le64(fadt + 132, facs_off);
        put_le64(fadt + 140, dsdt_off);
        put_le16(fadt + 46, cfg.sci_irq);
        put_le32(fadt + 56, cfg.pm1a_evt_blk);
        put_le32(fadt + 64, cfg.pm1a_cnt_blk);
        put_le32(fadt + 76, cfg.pm_tmr_blk);
        fadt[88] = 4u;
        fadt[89] = 2u;
        fadt[90] = 0u;
        fadt[91] = 4u;
        put_le16(fadt + 96, 0xffffu);
        put_le16(fadt + 98, 0xffffu);
        put_le16(fadt + 109, 3u);
        put_le32(fadt + 112, 0u);  // Do not advertise RESET_REG_SUP until full guest reset is implemented.
        auto put_gas = [](uint8_t *dst, uint8_t space, uint8_t bit_width, uint8_t access_size, uint64_t addr) noexcept {
            dst[0] = space;
            dst[1] = bit_width;
            dst[2] = 0u;
            dst[3] = access_size;
            put_le64(dst + 4, addr);
        };
        put_gas(fadt + 148, 1u, 32u, 2u, cfg.pm1a_evt_blk);  // X_PM1a_EVT_BLK
        put_gas(fadt + 172, 1u, 16u, 2u, cfg.pm1a_cnt_blk);  // X_PM1a_CNT_BLK
        put_gas(fadt + 208, 1u, 32u, 3u, cfg.pm_tmr_blk);    // X_PM_TMR_BLK
        // Leave fadt[9] == 0: OVMF etc/table-loader runs ADD_POINTER on FACS/DSDT
        // and then ADD_CHECKSUM (CalculateCheckSum8), which requires initial 0.

        // 5. MADT (APIC)
        uint8_t *madt = out_tables + madt_off;
        zero_bytes(madt, madt_bytes);
        init_sdt_header(madt, "APIC", madt_bytes, 1u, "WINGUEST");
        put_le32(madt + 36, static_cast<uint32_t>(cfg.lapic_base));
        put_le32(madt + 40, 1u);
        madt[44] = 1u;
        madt[45] = 12u;
        madt[46] = cfg.ioapic_id;  // Must match the guest IOAPIC model.
        madt[47] = 0u;
        put_le32(madt + 48, static_cast<uint32_t>(cfg.ioapic_base));
        put_le32(madt + 52, 0u);
        for (uint32_t i = 0; i < cfg.cpu_count; ++i) {
            uint8_t *lapic = madt + 56u + 8u * i;
            lapic[0] = 0u;
            lapic[1] = 8u;
            lapic[2] = static_cast<uint8_t>(i);
            lapic[3] = static_cast<uint8_t>(i);
            put_le32(lapic + 4, 1u);
        }
        // Interrupt Source Override: ISA IRQ0 (PIT) -> GSI 2 (matches pc_firmware::poll_pit0).
        uint8_t *iso0 = madt + 56u + 8u * cfg.cpu_count;
        iso0[0] = 2u;   // Type 2: Interrupt Source Override
        iso0[1] = 10u;  // Length
        iso0[2] = 0u;   // Bus: ISA
        iso0[3] = 0u;   // Source: IRQ0
        put_le32(iso0 + 4, cfg.pit_gsi);
        put_le16(iso0 + 8, 0u);  // Flags: conforms to bus specifications
        madt[9] = static_cast<uint8_t>(0u - checksum(madt, madt_bytes));

        // 6. CPU SSDT
        uint32_t ssdt_bytes = 0;
        if (!build_cpu_ssdt(cfg.cpu_count, out_tables + ssdt_off, out_cap - ssdt_off, ssdt_bytes))
            return false;

        // 7. 64-byte root pointer table for OVMF etc/table-loader
        zero_bytes(out_tables, kPtrBytes);
        put_le32(out_tables + 0, fadt_off);
        put_le32(out_tables + 4, madt_off);
        put_le32(out_tables + 8, hpet_off);
        put_le32(out_tables + 12, ssdt_off);

        out_layout = {facs_off, dsdt_off,   dsdt_bytes, hpet_off,   fadt_off,
                      madt_off, madt_bytes, ssdt_off,   ssdt_bytes, ssdt_off + ssdt_bytes};
        return true;
    }

    bool acpi_builder::build_loader(const acpi_table_layout &layout, uint8_t *out_loader, size_t out_cap) noexcept {
        if (!out_loader || out_cap < kLoaderBytes)
            return false;

        uint8_t name[56]{};
        copy_bytes(name, "etc/acpi/tables", 15u);

        size_t idx = 0;
        uint8_t alloc_payload[61]{};
        copy_bytes(alloc_payload, name, 56u);
        put_le32(alloc_payload + 56, 64u);
        alloc_payload[60] = 1u;
        emit_loader_cmd(out_loader + (idx++) * kLoaderCommandBytes, 1u, alloc_payload, sizeof(alloc_payload));

        struct pointer_patch {
                uint32_t offset;
                uint8_t width;
        };

        const pointer_patch patches[] = {
            {0u, 4u},
            {4u, 4u},
            {8u, 4u},
            {12u, 4u},
            {layout.fadt_offset + 36u, 4u},   // FIRMWARE_CTRL
            {layout.fadt_offset + 40u, 4u},   // DSDT
            {layout.fadt_offset + 132u, 8u},  // X_FIRMWARE_CTRL
            {layout.fadt_offset + 140u, 8u},  // X_DSDT
        };
        for (const auto &patch : patches) {
            uint8_t ptr_payload[117]{};
            copy_bytes(ptr_payload, name, 56u);
            copy_bytes(ptr_payload + 56, name, 56u);
            put_le32(ptr_payload + 112, patch.offset);
            ptr_payload[116] = patch.width;
            emit_loader_cmd(out_loader + (idx++) * kLoaderCommandBytes, 2u, ptr_payload, sizeof(ptr_payload));
        }

        uint8_t csum_payload[68]{};
        copy_bytes(csum_payload, name, 56u);
        put_le32(csum_payload + 56, layout.fadt_offset + 9u);
        put_le32(csum_payload + 60, layout.fadt_offset);
        put_le32(csum_payload + 64, 244u);
        emit_loader_cmd(out_loader + (idx++) * kLoaderCommandBytes, 3u, csum_payload, sizeof(csum_payload));
        return true;
    }

    bool acpi_builder::build_directory(uint32_t tables_bytes, uint8_t *out_dir, size_t out_cap) noexcept {
        if (!out_dir || out_cap < kDirectoryBytes)
            return false;
        zero_bytes(out_dir, kDirectoryBytes);
        put_be32(out_dir, 3u);

        struct entry {
                uint32_t size;
                uint16_t key;
                const char *name;
                size_t name_len;
        };

        const entry entries[3] = {
            {28u, 0x20u, "etc/ramfb", 9u},
            {tables_bytes, 0x21u, "etc/acpi/tables", 15u},
            {static_cast<uint32_t>(kLoaderBytes), 0x22u, "etc/table-loader", 16u},
        };
        for (size_t i = 0; i < 3u; ++i) {
            uint8_t *e = out_dir + 4u + i * 64u;
            put_be32(e + 0, entries[i].size);
            put_be16(e + 4, entries[i].key);
            put_be16(e + 6, 0u);
            copy_bytes(e + 8, entries[i].name, entries[i].name_len);
        }
        return true;
    }

}  // namespace syle::vm_devices

extern "C" bool syle_acpi_build_full_fwcfg(uint32_t cpu_count, uint8_t *out_tables, size_t tables_cap,
                                           uint32_t *out_tables_size, uint8_t *out_loader, size_t loader_cap,
                                           uint8_t *out_directory, size_t dir_cap) {
    if (!out_tables || !out_tables_size || !out_loader || !out_directory)
        return false;
    syle::vm_devices::plat_conf cfg{};
    cfg.cpu_count = cpu_count;
    syle::vm_devices::acpi_table_layout layout{};
    if (!syle::vm_devices::acpi_builder::build_full_tables(cfg, out_tables, tables_cap, layout))
        return false;
    if (!syle::vm_devices::acpi_builder::build_loader(layout, out_loader, loader_cap))
        return false;
    if (!syle::vm_devices::acpi_builder::build_directory(layout.total_bytes, out_directory, dir_cap))
        return false;
    *out_tables_size = layout.total_bytes;
    return true;
}
