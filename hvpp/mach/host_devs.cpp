#include "host_runtime.hpp"

#ifdef SYLE_KERNEL
namespace syle::mach::detail_rt {

        /* ---- Guest COM1 UART (0x3f8..0x3ff) two-phase staged PIO ---- */
        io_status krnl_uart_pio_stage(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                      uint64_t &token) noexcept {
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (port < 0x3f8u || port > 0x3ffu || width != 1u)
                return io_status::rejected;
            if (rt.uart_stage_active)
                return io_status::fault;
            const unsigned reg = static_cast<unsigned>(port - 0x3f8u);
            rt.uart_staged = rt.uart;
            uint8_t byte = static_cast<uint8_t>(val & 0xffu);
            const uint8_t saved_lcr = rt.uart_staged.lcr;
            if (write && reg == 0u && (saved_lcr & 0x80u) == 0u && (saved_lcr & ~0x34u) == 3u)
                rt.uart_staged.lcr = static_cast<uint8_t>(saved_lcr & ~0x04u);
            if (!linux_uart_access(&rt.uart_staged, reg, write, &byte))
                return io_status::rejected;
            if (write && reg == 0u && (saved_lcr & 0x80u) == 0u && (saved_lcr & ~0x34u) == 3u)
                rt.uart_staged.lcr = saved_lcr;
            if (!write)
                val = (val & ~UINT64_C(0xff)) | byte;
            rt.uart_stage_active = true;
            token = port;
            return io_status::ok;
        }

        void krnl_uart_pio_commit(void *ctx, uint64_t, bool publish) noexcept {
            if (!ctx)
                return;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (!rt.uart_stage_active)
                return;
            rt.uart_stage_active = false;
            if (publish) {
                rt.uart = rt.uart_staged;
                // THR writes can deassert IRQ4 just before the console drains
                // the byte. Preserve both edges even between firmware polls.
                if (rt.pc_fw_registered) rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&rt.uart));
            }
        }

        constexpr dev_ops kKernelUartOps{
            .pio_stage = krnl_uart_pio_stage,
            .pio_commit = krnl_uart_pio_commit,
        };

        /* ---- Guest virtio-blk (PCI 00:03.0 + BAR0 PIO 0xc000..0xc03f) & display MMIO ---- */
        // The queue retains its owner's context. Never admit or copy a DMA
        // buffer through another slot's currently selected GPA view.
        bool krnl_vro_admit(void *ctx, uint64_t gpa, size_t size, bool write) noexcept {
            if (!ctx)
                return false;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (!rt.manager || !rt.manager->memory() || size == 0u || gpa > UINT64_MAX - size)
                return false;
            auto *mem = rt.manager->memory();
            size_t done = 0u;
            while (done < size) {
                const uint64_t cur = gpa + done;
                const auto *r = mem->find(cur);
                if (!r || r->kind != region_kind::ram)
                    return false;
                if (write && (r->permissions & 2u) == 0u)
                    return false;
                if (!write && (r->permissions & 1u) == 0u)
                    return false;
                const size_t page_off = static_cast<size_t>(cur & 4095u);
                size_t chunk = 4096u - page_off;
                if (chunk > size - done)
                    chunk = size - done;
                if ((cur - r->gpa) + chunk > r->size)
                    return false;
                done += chunk;
            }
            return true;
        }

        bool krnl_vro_read(void *ctx, uint64_t gpa, void *out, size_t size) noexcept {
            if (!ctx)
                return false;
#ifdef SYLE_PERF
            perf::timer measure{static_cast<umach_kernel_runtime *>(ctx)->timings().services.memory};
#endif
            return krnl_guest_gpa_rw(ctx, gpa, out, size, false);
        }

        bool krnl_vro_write(void *ctx, uint64_t gpa, const void *in, size_t size) noexcept {
            if (!ctx)
                return false;
#ifdef SYLE_PERF
            perf::timer measure{static_cast<umach_kernel_runtime *>(ctx)->timings().services.memory};
#endif
            return krnl_guest_gpa_rw(ctx, gpa, const_cast<void *>(in), size, true);
        }

        void krnl_vro_release(void *) noexcept {
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
        }

#ifdef SYLE_PERF
        // Only wrap the guest-facing adapter. Keep the host binding and its
        // original callback context intact through flush and release.
        void time_block_ops(umach_kernel_runtime &rt, vro_block_ops &ops) noexcept {
            ops.ctx = &rt;
            ops.read = [](void *ctx, uint64_t lba, uint8_t *out) {
                auto &r = *static_cast<umach_kernel_runtime *>(ctx);
                perf::timer measure{r.timings().services.read};
                auto &s = r.boot_store.store;
                return s.read(s.ctx, lba, out);
            };
            ops.write = [](void *ctx, uint64_t lba, const uint8_t *in) {
                auto &r = *static_cast<umach_kernel_runtime *>(ctx);
                perf::timer measure{r.timings().services.write};
                auto &s = r.boot_store.store;
                return s.write(s.ctx, lba, in);
            };
            ops.flush = [](void *ctx) {
                auto &r = *static_cast<umach_kernel_runtime *>(ctx);
                perf::timer measure{r.timings().services.flush};
                auto &s = r.boot_store.store;
                return s.flush(s.ctx);
            };
            if (ops.batch_transfer) ops.batch_transfer = [](void *ctx, bool write, uint64_t lba, unsigned n, uint8_t *buf) {
                auto &r = *static_cast<umach_kernel_runtime *>(ctx);
                perf::timer measure{write ? r.timings().services.write : r.timings().services.read};
                auto &s = r.boot_store.store;
                return s.batch->transfer(s.ctx, write, lba, n, buf);
            };
        }
#endif

        io_status krnl_virtio_blk_pio_tx(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (!rt.virtio_disk_registered)
                return io_status::rejected;
            const bool is_notify = write && (port == static_cast<uint16_t>(rt.virtio_pio_base + 16u));
            const uint64_t t0 = is_notify ? krnl_host_now_ns(nullptr) : 0u;
            uint32_t v = static_cast<uint32_t>(val);
#ifdef SYLE_PERF
            const auto begin = is_notify ? perf::stamp() : 0;
#endif
            const bool ok = vrt_io(&rt.virtio_disk, port, width, write, &v);
#ifdef SYLE_PERF
            if (is_notify) rt.timings().services.notify.add(perf::stamp() - begin);
#endif
            if (!ok)
                return io_status::fault;
            if (!write && port == rt.virtio_pio_base + 19u && (v & 1u))
                ++rt.perf.disk_isr_acks;
            if (is_notify) {
                const uint64_t t1 = krnl_host_now_ns(nullptr);
                ++rt.perf.virtio_notifies;
                if (t1 >= t0)
                    rt.perf.virtio_ns += (t1 - t0);
            }
            if (!write)
                val = v;
            return io_status::ok;
        }
        constexpr dev_ops kKernelVirtioBlkOps{.pio_tx = krnl_virtio_blk_pio_tx};

        io_status krnl_pci_cfg_addr_pio_stage(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                              uint64_t &out_tx_id) noexcept {
            out_tx_id = 0u;
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (port == 0xcf9u && width == 1u)
                return rt.pc_fw.handle_reset_port(width, write, val);
            if (port == 0xcfbu && width == 1u) {
                if (!write)
                    val = 0u;
                return io_status::ok;
            }
            if (port != 0xcf8u || width != 4u)
                return io_status::rejected;
            if (write) {
                if (rt.pci_cfg_addr_stage_active)
                    return io_status::fault;
                rt.pci_cfg_addr_staged = static_cast<uint32_t>(val);
                rt.pci_cfg_addr_stage_active = true;
                out_tx_id = 1u;
                return io_status::ok;
            }
            val = rt.pci_cfg_addr;
            return io_status::ok;
        }

        void krnl_pci_cfg_addr_pio_commit(void *ctx, uint64_t tx_id, bool publish) noexcept {
            if (!ctx)
                return;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (tx_id == 1u && rt.pci_cfg_addr_stage_active) {
                if (publish)
                    rt.pci_cfg_addr = rt.pci_cfg_addr_staged;
                rt.pci_cfg_addr_stage_active = false;
                rt.pci_cfg_addr_staged = 0u;
            }
        }

        io_status krnl_pci_cfg_data_pio_tx(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (port < 0xcfcu || port > 0xcffu || (width != 1u && width != 2u && width != 4u))
                return io_status::rejected;
            const unsigned byte_off = static_cast<unsigned>(port - 0xcfcu);
            if (byte_off + width > 4u || (byte_off % width) != 0u)
                return io_status::rejected;
            const uint32_t addr = rt.pci_cfg_addr;
            if ((addr & UINT32_C(0x80000000)) == 0u) {
                if (!write)
                    val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
                return io_status::ok;
            }
            const uint32_t bus_num = (addr >> 16) & 0xffu;
            const uint32_t dev_fn = (addr >> 8) & 0xffu;
            const unsigned reg_off = (addr & 0xfcu) + byte_off;
            if (bus_num != 0u) {
                if (!write)
                    val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
                return io_status::ok;
            }
            if (dev_fn == 0x00u || dev_fn == 0x08u || dev_fn == 0x0bu)
                return rt.pc_fw.handle_pci_cfg(static_cast<uint8_t>(dev_fn), reg_off, width, write, val);
            if (dev_fn == 0x18u && rt.virtio_disk_registered) {
                ++rt.perf.vrt_cfg;
                const uint32_t saved_bar = rt.virtio_disk.bar;
                const bool saved_probe = rt.virtio_disk.probe;
                const uint16_t old_base = rt.virtio_pio_base;
                const bool was_mapped = rt.virtio_pio_mapped;
                uint32_t v = static_cast<uint32_t>(val);
                if (!vrt_config(&rt.virtio_disk, reg_off, width, write, &v))
                    return io_status::fault;
                if (write && reg_off == 0x10u && rt.manager) {
                    const bool should_map = !rt.virtio_disk.probe && rt.virtio_disk.bar != 0u &&
                                            rt.virtio_disk.bar <= 0xffc0u;
                    const uint16_t target_base =
                        should_map ? static_cast<uint16_t>(rt.virtio_disk.bar) : 0u;
                    if (rt.virtio_pio_mapped && (!should_map || target_base != rt.virtio_pio_base)) {
                        (void)rt.manager->bus_devs().unregister_pio(rt.virtio_pio_base, 64u, &rt);
                        rt.virtio_pio_mapped = false;
                    }
                    if (should_map && !rt.virtio_pio_mapped) {
                        if (!rt.manager->bus_devs().register_pio(target_base, 64u, &rt,
                                                            &kKernelVirtioBlkOps)) {
                            rt.virtio_disk.bar = saved_bar;
                            rt.virtio_disk.probe = saved_probe;
                            if (was_mapped) {
                                (void)rt.manager->bus_devs().register_pio(old_base, 64u, &rt,
                                                                     &kKernelVirtioBlkOps);
                                rt.virtio_pio_base = old_base;
                                rt.virtio_pio_mapped = true;
                            }
                            return io_status::fault;
                        }
                        rt.virtio_pio_base = target_base;
                        rt.virtio_pio_mapped = true;
                    }
                }
                if (!write)
                    val = v;
                return io_status::ok;
            }
            if (rt.pt_grant_count == 0u) {
                if (!write)
                    val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
                return io_status::ok;
            }
            return krnl_pt_guest_pci_cfg(rt, static_cast<uint8_t>(dev_fn), reg_off, width, write, val);
        }

        io_status krnl_display_mmio_tx(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            constexpr uint64_t kDisplayMmioBase = UINT64_C(0xfd000000);
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (rt.index != 0u || !rt.display_bound ||
                rt.framebuffer.valid != 1u || !rt.framebuffer.base)
                return io_status::fault;
            if ((width != 1u && width != 2u && width != 4u && width != 8u) ||
                gpa < kDisplayMmioBase)
                return io_status::rejected;
            const uint64_t offset = gpa - kDisplayMmioBase;
            if (offset > rt.framebuffer.size || width > rt.framebuffer.size - offset)
                return io_status::rejected;
            auto *ptr = reinterpret_cast<volatile uint8_t *>(static_cast<uintptr_t>(rt.framebuffer.base) + offset);
            if (write) {
                for (uint8_t i = 0u; i < width; ++i)
                    ptr[i] = static_cast<uint8_t>((val >> (i * 8u)) & 0xffu);
            } else {
                uint64_t out = 0u;
                for (uint8_t i = 0u; i < width; ++i)
                    out |= static_cast<uint64_t>(ptr[i]) << (i * 8u);
                val = out;
            }
            return io_status::ok;
        }

        constexpr dev_ops kKernelPciCfgOps{.pio_stage = krnl_pci_cfg_addr_pio_stage, .pio_commit = krnl_pci_cfg_addr_pio_commit};
        constexpr dev_ops kKernelPciCfgDataOps{.pio_tx = krnl_pci_cfg_data_pio_tx};
        constexpr dev_ops kKernelDisplayOps{.mmio_tx = krnl_display_mmio_tx};

        /* ---- fw_cfg (0x510..0x51b) & etc/ramfb discovery + host GOP scanout ---- */
        uint32_t bswap32_u(uint32_t x) noexcept {
            return ((x & 0xffu) << 24) | ((x & 0xff00u) << 8) | ((x >> 8) & 0xff00u) | ((x >> 24) & 0xffu);
        }

        uint64_t bswap64_u(uint64_t x) noexcept {
            return (static_cast<uint64_t>(bswap32_u(static_cast<uint32_t>(x))) << 32) |
                   bswap32_u(static_cast<uint32_t>(x >> 32));
        }

        struct smp_loader_allocate { uint8_t type[4]; char file[56]; uint8_t alignment[4], zone, pad[63]; };
        struct smp_loader_pointer { uint8_t type[4]; char file[56], target[56]; uint8_t offset[4], width, pad[7]; };
        struct fw_smp_loader_t { smp_loader_allocate allocate; smp_loader_pointer madt, hpet; };
        constexpr fw_smp_loader_t kSmpFwCfgLoader = {
            {{1}, "etc/acpi/tables", {16}, 1, {0}},
            {{2}, "etc/acpi/tables", "etc/acpi/tables", {0}, 8, {0}},
            {{2}, "etc/acpi/tables", "etc/acpi/tables", {8}, 8, {0}},
        };
        static_assert(sizeof(kSmpFwCfgLoader) == 384u, "kSmpFwCfgLoader size");

        bool build_minimal_smp_fwcfg(umach_kernel_runtime &rt, uint32_t vcpus) noexcept {
            if (vcpus <= 1u || vcpus > FFC_MAX_CPUS)
                return false;
            constexpr uint8_t kMadtHdr[44] = {
                'A','P','I','C', 0,0,0,0, 5,0, 'S','Y','L','E',' ',' ',
                'S','Y','L','E',' ','S','M','P', 1,0,0,0, 'S','Y','L','E', 1,0,0,0,
                0,0,0xe0,0xfe, 1,0,0,0
            };
            constexpr uint8_t kHpetTbl[56] = {
                'H','P','E','T', 56,0,0,0, 1,21, 'S','Y','L','E',' ',' ',
                'S','Y','L','E','H','P','E','T', 1,0,0,0, 'S','Y','L','E', 1,0,0,0,
                1,0x20,0x86,0x80, 0,0,0,0, 0,0,0xd0,0xfe, 0,0,0,0, 0,128,0,0
            };
            const uint32_t madt_size = static_cast<uint32_t>(sizeof(kMadtHdr)) + 8u * vcpus;
            const uint32_t total = 16u + madt_size + static_cast<uint32_t>(sizeof(kHpetTbl));
            if (total > sizeof(rt.fw_cfg_smp_tables))
                return false;
            if (!syle::vm_devices::acpi_builder::build_directory(total, rt.fw_cfg_smp_dir,
                                                                 sizeof(rt.fw_cfg_smp_dir)))
                return false;
            /* Patch loader size entry (file[2], offset 4 + 2*64 = 132) to sizeof(kSmpFwCfgLoader) = 384 (0x180). */
            rt.fw_cfg_smp_dir[132u] = 0u;
            rt.fw_cfg_smp_dir[133u] = 0u;
            rt.fw_cfg_smp_dir[134u] = static_cast<uint8_t>((sizeof(kSmpFwCfgLoader) >> 8) & 0xffu);
            rt.fw_cfg_smp_dir[135u] = static_cast<uint8_t>(sizeof(kSmpFwCfgLoader) & 0xffu);

            for (size_t i = 0u; i < total; ++i)
                rt.fw_cfg_smp_tables[i] = 0u;
            auto put_le64 = [](uint8_t *p, uint64_t val) noexcept {
                for (unsigned k = 0u; k < 8u; ++k)
                    p[k] = static_cast<uint8_t>((val >> (8u * k)) & 0xffu);
            };
            put_le64(rt.fw_cfg_smp_tables, 16u);
            put_le64(rt.fw_cfg_smp_tables + 8u, 16u + madt_size);
            uint8_t *madt = rt.fw_cfg_smp_tables + 16u;
            for (size_t i = 0u; i < sizeof(kMadtHdr); ++i)
                madt[i] = kMadtHdr[i];
            madt[4] = static_cast<uint8_t>(madt_size & 0xffu);
            madt[5] = static_cast<uint8_t>((madt_size >> 8) & 0xffu);
            madt[6] = static_cast<uint8_t>((madt_size >> 16) & 0xffu);
            madt[7] = static_cast<uint8_t>((madt_size >> 24) & 0xffu);
            for (uint32_t i = 0u; i < vcpus; ++i) {
                uint8_t *cpu = madt + sizeof(kMadtHdr) + 8u * i;
                cpu[1] = 8u;
                cpu[2] = static_cast<uint8_t>(i & 0xffu);
                cpu[3] = static_cast<uint8_t>(i & 0xffu);
                cpu[4] = 1u;
            }
            uint8_t sum = 0u;
            for (uint32_t i = 0u; i < madt_size; ++i)
                sum = static_cast<uint8_t>(sum + madt[i]);
            madt[9] = static_cast<uint8_t>(0u - sum);
            for (size_t i = 0u; i < sizeof(kHpetTbl); ++i)
                madt[madt_size + i] = kHpetTbl[i];
            rt.fw_cfg_smp_tables_size = total;
            return true;
        }

        uint8_t fwcfg_read_item_byte(const umach_kernel_runtime &rt, uint16_t sel, uint64_t off) noexcept {
            if (sel == 0x0000u) {
                static constexpr uint8_t kSig[4]{'Q', 'E', 'M', 'U'};
                return (off < 4u) ? kSig[off] : 0u;
            }
            if (sel == 0x0001u) {
                static constexpr uint8_t kId[4]{0x03u, 0x00u, 0x00u, 0x00u};
                return (off < 4u) ? kId[off] : 0u;
            }
            if (sel == 0x0003u)
                return (off < 8u) ? rt.fw_cfg_ram_size_le[off] : 0u;
            if (sel == 0x0005u || sel == 0x000fu)
                return (off < 2u) ? rt.fw_cfg_cpu_count_le[off] : 0u;
            if (sel == 0x000eu)
                return 0u;
            if (sel == 0x0017u || sel == 0x0008u || sel == 0x000bu || sel == 0x0014u)
                return 0u;
            if (sel == 0x0019u && rt.index != 0u) {
                // Both ACPI directories start with etc/ramfb. Omit this file
                // while preserving the selectors of the two remaining files.
                if (!rt.fw_cfg_acpi_ready && !rt.fw_cfg_smp_ready)
                    return 0u;
                if (off < 4u)
                    return off == 3u ? 2u : 0u;
                if (off >= 4u + 2u * 64u)
                    return 0u;
                off += 64u;
            }
            if (rt.fw_cfg_acpi_ready) {
                if (sel == 0x0019u)
                    return (off < sizeof(rt.fw_cfg_acpi_dir)) ? rt.fw_cfg_acpi_dir[off] : 0u;
                if (sel == 0x0021u)
                    return (off < rt.fw_cfg_acpi_tables_size) ? rt.fw_cfg_acpi_tables[off] : 0u;
                if (sel == 0x0022u)
                    return (off < sizeof(rt.fw_cfg_acpi_loader)) ? rt.fw_cfg_acpi_loader[off] : 0u;
            }
            if (rt.fw_cfg_smp_ready) {
                if (sel == 0x0019u)
                    return (off < sizeof(rt.fw_cfg_smp_dir)) ? rt.fw_cfg_smp_dir[off] : 0u;
                if (sel == 0x0021u)
                    return (off < rt.fw_cfg_smp_tables_size) ? rt.fw_cfg_smp_tables[off] : 0u;
                if (sel == 0x0022u) {
                    const auto *ldr = reinterpret_cast<const uint8_t *>(&kSmpFwCfgLoader);
                    return (off < sizeof(kSmpFwCfgLoader)) ? ldr[off] : 0u;
                }
            }
            if (sel == 0x0019u) {
                /* 4B BE count (1) + 64B FWCfgFile ("etc/ramfb", sel=0x0020, size=28) */
                if (off >= 68u)
                    return 0u;
                if (off == 3u)
                    return 1u;
                if (off == 7u)
                    return 28u;
                if (off == 8u)
                    return 0x00u;
                if (off == 9u)
                    return 0x20u;
                if (off >= 12u && off < 21u) {
                    static constexpr char kName[10] = "etc/ramfb";
                    return static_cast<uint8_t>(kName[off - 12u]);
                }
                return 0u;
            }
            return 0u;
        }

        io_status krnl_fwcfg_stage_dma(umach_kernel_runtime &rt, uint64_t desc_gpa,
                                       umach_kernel_runtime::fw_cfg_stage_state &st) noexcept {
            uint8_t raw[16]{};
            if (!krnl_ram_range_owned(rt, desc_gpa, 16u))
                return io_status::rejected;
            if (!krnl_guest_gpa_rw(&rt, desc_gpa, raw, 16u, false))
                return io_status::fault;
            const uint32_t ctl = bswap32_u(*reinterpret_cast<const uint32_t *>(raw));
            const uint32_t len = bswap32_u(*reinterpret_cast<const uint32_t *>(raw + 4u));
            const uint64_t addr = bswap64_u(*reinterpret_cast<const uint64_t *>(raw + 8u));
            const bool sel_op = (ctl & 0x08u) != 0u;
            const bool read_op = (ctl & 0x02u) != 0u;
            const bool skip_op = (ctl & 0x04u) != 0u;
            const bool write_op = (ctl & 0x10u) != 0u;
            if ((ctl & ~UINT32_C(0xffff001e)) != 0u || (ctl & 1u) != 0u)
                return io_status::rejected;
            const uint16_t eff_sel = sel_op ? static_cast<uint16_t>(ctl >> 16) : rt.fw_cfg_selector;
            const uint64_t start_cursor = sel_op ? 0u : rt.fw_cfg_cursor;
            uint64_t next_cursor = start_cursor;

            st = {};
            st.has_dma_hi = true;
            st.dma_hi = 0u;
            st.has_dma = true;
            st.dma_desc_gpa = desc_gpa;
            if (sel_op) {
                st.has_sel = true;
                st.sel = eff_sel;
                st.has_cursor = true;
                st.cursor = 0u;
            }

            if (write_op) {
                if (rt.index != 0u || eff_sel != 0x0020u || len != 28u || !krnl_ram_range_owned(rt, addr, 28u))
                    return io_status::rejected;
                uint8_t cfg[28]{};
                if (!krnl_guest_gpa_rw(&rt, addr, cfg, 28u, false))
                    return io_status::fault;
                const uint64_t fb_gpa = bswap64_u(*reinterpret_cast<const uint64_t *>(cfg));
                const uint32_t fourcc = bswap32_u(*reinterpret_cast<const uint32_t *>(cfg + 8u));
                const uint32_t flags = bswap32_u(*reinterpret_cast<const uint32_t *>(cfg + 12u));
                const uint32_t w = bswap32_u(*reinterpret_cast<const uint32_t *>(cfg + 16u));
                const uint32_t h = bswap32_u(*reinterpret_cast<const uint32_t *>(cfg + 20u));
                const uint32_t stride = bswap32_u(*reinterpret_cast<const uint32_t *>(cfg + 24u));
                const uint64_t row_bytes = static_cast<uint64_t>(w) * 4u;
                const uint64_t span = (h > 0u)
                                          ? (static_cast<uint64_t>(h - 1u) * stride + row_bytes)
                                          : 0u;
                if (fourcc != UINT32_C(0x34325258) || flags != 0u || w < 16u || w > 1024u ||
                    h < 16u || h > 768u || stride < row_bytes ||
                    !krnl_ram_range_owned(rt, fb_gpa, span))
                    return io_status::rejected;
                st.has_ramfb = true;
                st.ramfb_addr = fb_gpa;
                st.ramfb_width = w;
                st.ramfb_height = h;
                st.ramfb_stride = stride;
            } else if (read_op) {
                if (len > 65536u || (len > 0u && !krnl_ram_range_owned(rt, addr, len)))
                    return io_status::rejected;
                st.dma_read = true;
                st.dma_dst_gpa = addr;
                st.dma_len = len;
                st.dma_sel = eff_sel;
                st.dma_src_cursor = start_cursor;
                next_cursor += len;
            } else if (skip_op) {
                next_cursor += len;
            }
            st.has_cursor = true;
            st.cursor = next_cursor;
            return io_status::ok;
        }

        io_status krnl_fwcfg_pio_stage(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                       uint64_t &token) noexcept {
            token = 0u;
            if (!ctx)
                return io_status::fault;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (rt.fw_cfg_faulted || rt.fw_cfg_stage_active)
                return io_status::fault;
            if (port == 0x510u && write && width == 2u) {
                umach_kernel_runtime::fw_cfg_stage_state st{};
                st.has_sel = true;
                st.sel = static_cast<uint16_t>(val & 0xffffu);
                st.has_cursor = true;
                st.cursor = 0u;
                rt.fw_cfg_staged = st;
                rt.fw_cfg_stage_active = true;
                token = port;
                return io_status::ok;
            }
            if (port == 0x511u && !write && width == 1u) {
                const uint8_t byte = fwcfg_read_item_byte(rt, rt.fw_cfg_selector, rt.fw_cfg_cursor);
                umach_kernel_runtime::fw_cfg_stage_state st{};
                st.has_cursor = true;
                st.cursor = rt.fw_cfg_cursor + 1u;
                rt.fw_cfg_staged = st;
                rt.fw_cfg_stage_active = true;
                val = (val & ~UINT64_C(0xff)) | byte;
                token = port;
                return io_status::ok;
            }
            if (port == 0x514u && !write && width == 4u) {
                val = UINT32_C(0x554d4551); /* "QEMU" */
                return io_status::ok;
            }
            if (port == 0x514u && write && width == 4u) {
                umach_kernel_runtime::fw_cfg_stage_state st{};
                st.has_dma_hi = true;
                st.dma_hi = bswap32_u(static_cast<uint32_t>(val));
                rt.fw_cfg_staged = st;
                rt.fw_cfg_stage_active = true;
                token = port;
                return io_status::ok;
            }
            if (port == 0x518u && write && width == 4u) {
                const uint32_t lo = bswap32_u(static_cast<uint32_t>(val));
                const uint64_t desc_gpa = (static_cast<uint64_t>(rt.fw_cfg_dma_hi) << 32) | lo;
                umach_kernel_runtime::fw_cfg_stage_state st{};
                const io_status rc = krnl_fwcfg_stage_dma(rt, desc_gpa, st);
                if (rc != io_status::ok)
                    return rc;
                rt.fw_cfg_staged = st;
                rt.fw_cfg_stage_active = true;
                token = port;
                return io_status::ok;
            }
            return io_status::rejected;
        }

        void krnl_fwcfg_pio_commit(void *ctx, uint64_t token, bool publish) noexcept {
            if (!ctx)
                return;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            if (!rt.fw_cfg_stage_active)
                return;
            const auto st = rt.fw_cfg_staged;
            rt.fw_cfg_staged = {};
            rt.fw_cfg_stage_active = false;
            if (!publish || token == 0u)
                return;
            if (st.has_dma_hi)
                rt.fw_cfg_dma_hi = st.dma_hi;
            if (st.has_dma) {
                bool dma_ok = true;
                if (st.dma_read && st.dma_len > 0u) {
                    uint8_t chunk[64]{};
                    uint32_t done = 0u;
                    while (done < st.dma_len) {
                        const uint32_t n = (st.dma_len - done < 64u) ? (st.dma_len - done) : 64u;
                        for (uint32_t i = 0u; i < n; ++i)
                            chunk[i] = fwcfg_read_item_byte(rt, st.dma_sel, st.dma_src_cursor + done + i);
                        if (!krnl_guest_gpa_rw(&rt, st.dma_dst_gpa + done, chunk, n, true)) {
                            dma_ok = false;
                            rt.fw_cfg_faulted = true;
                            break;
                        }
                        done += n;
                    }
                }
                uint32_t out_ctl = bswap32_u(dma_ok ? 0u : 1u);
                if (!krnl_guest_gpa_rw(&rt, st.dma_desc_gpa, &out_ctl, 4u, true)) {
                    rt.fw_cfg_faulted = true;
                    return;
                }
                if (!dma_ok)
                    return;
            }
            if (st.has_sel)
                rt.fw_cfg_selector = st.sel;
            if (st.has_cursor)
                rt.fw_cfg_cursor = st.cursor;
            if (st.has_ramfb) {
                rt.ramfb_addr = st.ramfb_addr;
                rt.ramfb_width = st.ramfb_width;
                rt.ramfb_height = st.ramfb_height;
                rt.ramfb_stride = st.ramfb_stride;
                rt.ramfb_active = true;
            }
        }

        constexpr dev_ops kKernelFwCfgOps{
            .pio_stage = krnl_fwcfg_pio_stage,
            .pio_commit = krnl_fwcfg_pio_commit,
        };

        void krnl_display_present_ramfb(umach_kernel_runtime &rt) noexcept {
            if (!rt.ramfb_active || !rt.display_bound || rt.framebuffer.valid != 1u || !rt.framebuffer.base)
                return;
#ifdef SYLE_PERF
            perf::timer measure{rt.timings().services.display};
#endif
            const uint32_t w =
                (rt.ramfb_width < rt.framebuffer.width) ? rt.ramfb_width : rt.framebuffer.width;
            const uint32_t h =
                (rt.ramfb_height < rt.framebuffer.height) ? rt.ramfb_height : rt.framebuffer.height;
            for (uint32_t y = 0u; y < h; ++y) {
                auto *dst = reinterpret_cast<volatile uint32_t *>(
                    static_cast<uintptr_t>(rt.framebuffer.base) +
                    static_cast<size_t>(y) * rt.framebuffer.stride * 4u);
                // Resolve the active guest and walk its memory once per span,
                // avoiding a topology lookup for each individual pixel.
                uint32_t pixels[256];
                for (uint32_t x = 0u; x < w; ++x) {
                    if ((x & 255u) == 0) {
                        const uint64_t src_gpa = rt.ramfb_addr + static_cast<uint64_t>(y) * rt.ramfb_stride + x * 4u;
                        const auto count = (w - x < 256u) ? w - x : 256u;
                        if (!krnl_guest_gpa_rw(&rt, src_gpa, pixels, count * 4u, false)) return;
                    }
                    uint32_t px = pixels[x & 255u];
                    if (rt.framebuffer.format == 0u) {
                        /* XRGB8888 (B,G,R,X in LE u32) -> RGBX */
                        const uint32_t r = (px >> 16) & 0xffu;
                        const uint32_t g = (px >> 8) & 0xffu;
                        const uint32_t b = px & 0xffu;
                        px = r | (g << 8) | (b << 16);
                    }
                    dst[x] = px;
                }
            }
        }

        void krnl_display_clear_host(umach_kernel_runtime &rt) noexcept {
            if (!rt.display_bound || rt.framebuffer.valid != 1u || !rt.framebuffer.base)
                return;
            auto *dst = reinterpret_cast<volatile uint8_t *>(static_cast<uintptr_t>(rt.framebuffer.base));
            for (uint64_t i = 0u; i < rt.framebuffer.size; ++i)
                dst[i] = 0u;
        }

    const dev_ops &krnl_uart_ops() noexcept { return kKernelUartOps; }
    const dev_ops &krnl_virtio_blk_ops() noexcept { return kKernelVirtioBlkOps; }
    const dev_ops &krnl_pci_cfg_ops() noexcept { return kKernelPciCfgOps; }
    const dev_ops &krnl_pci_cfg_data_ops() noexcept { return kKernelPciCfgDataOps; }
    const dev_ops &krnl_display_ops() noexcept { return kKernelDisplayOps; }
    const dev_ops &krnl_fwcfg_ops() noexcept { return kKernelFwCfgOps; }
    struct vro_io krnl_vrt_io_ops(umach_kernel_runtime &rt) noexcept {
        return {&rt, krnl_vro_admit, krnl_vro_read, krnl_vro_write, krnl_vro_release};
    }

}  // namespace syle::mach::detail_rt
#endif
