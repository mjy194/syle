#include "internal.hpp"
#include "../../include/krnl/diag.hpp"
#include "../acpi/acpi.hpp"
#include "../devices/platform_policy.h"

#include "../../include/syle/host_block.h"
#include "../../include/syle/host_i8042.h"
#include "../../include/syle/host_pointer.h"

namespace krnl::dev {

    namespace {

        constinit fb::info g_fb{};
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
        constinit host_block_binding g_boot_blk{};
#endif
        constinit bool g_boot_blk_active{};

        struct ecam_cache_entry final {
            uint64_t pa{};
            volatile uint8_t *va{};
        };
        constexpr uint32_t kEcamCacheCap = 16u;
        constinit ecam_cache_entry g_ecam_cache[kEcamCacheCap]{};
        constinit uint32_t g_ecam_cache_cnt{};

        volatile uint8_t *ecam_bus_va(uint16_t seg, uint8_t bus) noexcept {
            const uint64_t bus_pa = krnl::acpi::ecam_base(seg, bus);
            if (bus_pa == 0u)
                return nullptr;
            for (uint32_t i = 0u; i < g_ecam_cache_cnt; ++i) {
                if (g_ecam_cache[i].pa == bus_pa)
                    return g_ecam_cache[i].va;
            }
            // Cap total MMIO bus mappings to kEcamCacheCap so uncached buses degrade safely
            // instead of repeatedly allocating new MMIO VA windows on every config access.
            if (g_ecam_cache_cnt >= kEcamCacheCap)
                return nullptr;
            const auto mapped = krnl::mem::pgt::mmio(bus_pa, 1024u * 1024u, krnl::mem::pgt::cache::uc);
            if (!mapped)
                return nullptr;
            auto *va = reinterpret_cast<volatile uint8_t *>(mapped.get());
            g_ecam_cache[g_ecam_cache_cnt++] = {bus_pa, va};
            return va;
        }

        uint32_t legacy_cfg_rd32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
#ifdef SYLE_KERNEL
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                                  (static_cast<uint32_t>(dev & 31u) << 11u) |
                                  (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
            uint32_t out = 0xffffffffu;
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("inl %1, %0" : "=a"(out) : "Nd"(static_cast<uint16_t>(0xcfcu)));
            return out;
#else
            (void)bus;
            (void)dev;
            (void)fn;
            (void)off;
            return 0xffffffffu;
#endif
        }

        void legacy_cfg_wr32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t val) noexcept {
#ifdef SYLE_KERNEL
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                                  (static_cast<uint32_t>(dev & 31u) << 11u) |
                                  (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("outl %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu)));
#else
            (void)bus;
            (void)dev;
            (void)fn;
            (void)off;
            (void)val;
#endif
        }

        void legacy_cfg_wr16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) noexcept {
#ifdef SYLE_KERNEL
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16u) |
                                  (static_cast<uint32_t>(dev & 31u) << 11u) |
                                  (static_cast<uint32_t>(fn & 7u) << 8u) | static_cast<uint32_t>(off & 0xfcu);
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("outw %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu + (off & 2u))));
#else
            (void)bus;
            (void)dev;
            (void)fn;
            (void)off;
            (void)val;
#endif
        }

        uint16_t cfg_rd16(pci::bdf loc, uint16_t off) noexcept {
            const uint32_t v = pci::cfg_rd32(loc, static_cast<uint16_t>(off & ~3u));
            return static_cast<uint16_t>((v >> ((off & 2u) * 8u)) & 0xffffu);
        }

        uint8_t pci_find_cap(pci::bdf loc, uint8_t cap_id) noexcept {
            const uint32_t st = pci::cfg_rd32(loc, 0x04u);
            if ((st & (1u << 20u)) == 0u)
                return 0u;
            uint8_t ptr = static_cast<uint8_t>(pci::cfg_rd32(loc, 0x34u) & 0xfcu);
            for (unsigned hops = 0u; ptr >= 0x40u && hops < 48u; ++hops) {
                const uint32_t hdr = pci::cfg_rd32(loc, ptr);
                if (static_cast<uint8_t>(hdr & 0xffu) == cap_id)
                    return ptr;
                ptr = static_cast<uint8_t>((hdr >> 8u) & 0xfcu);
            }
            return 0u;
        }

    }  // namespace

    namespace fb {
        void register_info(const info &fb_in) noexcept {
            if (!fb_in.valid || fb_in.width == 0u || fb_in.height == 0u || fb_in.stride < fb_in.width) {
                g_fb = {};
                return;
            }
            g_fb = fb_in;
            if (!g_fb.va)
                g_fb.va = krnl::mem::pgt::fb();
            g_fb.valid = true;
        }
    }  // namespace fb

    // Internal boot registration hook for framebuffer metadata.
    void register_fb(const syle_framebuffer &raw, krnl::ptr<std::byte> va) noexcept {
        if (!raw.valid || raw.format > 1u || raw.width == 0u || raw.height == 0u || raw.stride < raw.width) {
            g_fb = {};
            return;
        }
        fb::info next{};
        next.va = va ? va : krnl::mem::pgt::fb();
        next.pa = raw.base;
        next.size = raw.size;
        next.width = raw.width;
        next.height = raw.height;
        next.stride = raw.stride;
        next.format = (raw.format == 1u) ? fb::fmt::bgrx8 : fb::fmt::rgbx8;
        next.valid = true;
        fb::register_info(next);
    }

    namespace chr {

        bool ready() noexcept {
#ifdef SYLE_KERNEL
            uint8_t lsr = 0xffu;
            __asm__ volatile("inb %1,%0" : "=a"(lsr) : "Nd"(static_cast<uint16_t>(0x3fdu)));
            return lsr != 0xffu;
#else
            return false;
#endif
        }

        int getc() noexcept {
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_HOST_UART_INPUT)
            return krnl::diag::log::uart_getc();
#elif defined(SYLE_KERNEL)
            uint8_t lsr = 0xffu;
            __asm__ volatile("inb %1,%0" : "=a"(lsr) : "Nd"(static_cast<uint16_t>(0x3fdu)));
            if (lsr == 0xffu)
                return kUnavailable;
            if ((lsr & 0x01u) == 0u)
                return kEmpty;
            uint8_t b = 0u;
            __asm__ volatile("inb %1,%0" : "=a"(b) : "Nd"(static_cast<uint16_t>(0x3f8u)));
            return static_cast<int>(b);
#else
            return kUnavailable;
#endif
        }

        void putc(uint8_t ch) noexcept {
            const char c = static_cast<char>(ch);
            krnl::diag::log::write(&c, 1u);
        }

        size_t rd(uint8_t *buf, size_t max_len) noexcept {
            if (!buf || max_len == 0u)
                return 0u;
            size_t n = 0u;
            while (n < max_len) {
                const int c = getc();
                if (c < 0)
                    break;
                buf[n++] = static_cast<uint8_t>(c);
            }
            return n;
        }

        size_t wr(const uint8_t *buf, size_t len) noexcept {
            if (!buf || len == 0u)
                return 0u;
            krnl::diag::log::write(reinterpret_cast<const char *>(buf), len);
            return len;
        }

    }  // namespace chr

    namespace inp {

        bool ptr_ready() noexcept {
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            return host_pointer_present();
#else
            return false;
#endif
        }

        bool poll_ptr(ptr_evt &out) noexcept {
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            host_pointer_sample sample{};
            if (!host_pointer_read(&sample))
                return false;
            out = {sample.buttons, sample.dx, sample.dy};
            return true;
#else
            (void)out;
            return false;
#endif
        }

        bool key_ready() noexcept {
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            const uint8_t st = host_i8042_status();
            return (st & 0x01u) != 0u && (st & 0x20u) == 0u;
#else
            return false;
#endif
        }

        bool poll_key(key_evt &out) noexcept {
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            if (!key_ready())
                return false;
            const uint8_t raw = host_i8042_read_data();
            out = {};
            if (raw == 0xe0u) {
                out.ext = true;
                if (key_ready()) {
                    const uint8_t next = host_i8042_read_data();
                    out.released = (next & 0x80u) != 0u;
                    out.code = static_cast<uint8_t>(next & 0x7fu);
                }
                return true;
            }
            out.released = (raw & 0x80u) != 0u;
            out.code = static_cast<uint8_t>(raw & 0x7fu);
            return true;
#else
            (void)out;
            return false;
#endif
        }

    }  // namespace inp

    namespace fb {

        info get() noexcept {
            return g_fb;
        }

        bool ready() noexcept {
            return g_fb.valid;
        }

    }  // namespace fb

    namespace blk {

        bool dev::open_boot() noexcept {
            if (_open || g_boot_blk_active)
                return false;
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            if (!host_block_bind(&g_boot_blk))
                return false;
            g_boot_blk_active = true;
            _impl = &g_boot_blk;
            _sectors = g_boot_blk.store.sectors;
            _open = true;
            return true;
#else
            return false;
#endif
        }

        bool dev::close() noexcept {
            if (!_open)
                return true;
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            auto *b = static_cast<host_block_binding *>(_impl);
            if (!b || !host_block_close(b))
                return false;
            g_boot_blk_active = false;
            _impl = nullptr;
            _sectors = 0u;
            _open = false;
            return true;
#else
            return false;
#endif
        }

        bool dev::rd(uint64_t lba, uint8_t out[kSectorSize]) noexcept {
            if (!_open || !_impl || !out || lba >= _sectors)
                return false;
            auto *b = static_cast<host_block_binding *>(_impl);
            return b->store.read && b->store.read(b->store.ctx, lba, out);
        }

        bool dev::wr(uint64_t lba, const uint8_t in[kSectorSize]) noexcept {
            if (!_open || !_impl || !in || lba >= _sectors)
                return false;
            auto *b = static_cast<host_block_binding *>(_impl);
            return b->store.write && b->store.write(b->store.ctx, lba, in);
        }

        bool dev::flush() noexcept {
            if (!_open || !_impl)
                return false;
            auto *b = static_cast<host_block_binding *>(_impl);
            return b->store.flush && b->store.flush(b->store.ctx);
        }

        prog dev::svc(void (*work)(void *), void *ctx) noexcept {
            if (!_open || !_impl)
                return prog::rejected;
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            auto *b = static_cast<host_block_binding *>(_impl);
            const auto r = host_block_service(b, work, ctx);
            if (r == HOST_BLOCK_DONE)
                return prog::done;
            if (r == HOST_BLOCK_PENDING)
                return prog::pending;
            return prog::rejected;
#else
            (void)work;
            (void)ctx;
            return prog::rejected;
#endif
        }

    }  // namespace blk

    namespace pci {

        uint32_t cfg_rd32(bdf loc, uint16_t off) noexcept {
            if (loc.dev >= 32u || loc.fn >= 8u || off >= 4096u || (off & 3u) != 0u)
                return 0xffffffffu;
            if (volatile uint8_t *base = ecam_bus_va(loc.seg, loc.bus)) {
                const size_t idx = (static_cast<size_t>(loc.dev) << 15u) |
                                   (static_cast<size_t>(loc.fn) << 12u) | static_cast<size_t>(off);
                return *reinterpret_cast<volatile uint32_t *>(base + idx);
            }
            if (loc.seg != 0u || off >= 256u)
                return 0xffffffffu;
            return legacy_cfg_rd32(loc.bus, loc.dev, loc.fn, static_cast<uint8_t>(off));
        }

        void cfg_wr32(bdf loc, uint16_t off, uint32_t val) noexcept {
            if (loc.dev >= 32u || loc.fn >= 8u || off >= 4096u || (off & 3u) != 0u)
                return;
            if (volatile uint8_t *base = ecam_bus_va(loc.seg, loc.bus)) {
                const size_t idx = (static_cast<size_t>(loc.dev) << 15u) |
                                   (static_cast<size_t>(loc.fn) << 12u) | static_cast<size_t>(off);
                *reinterpret_cast<volatile uint32_t *>(base + idx) = val;
                return;
            }
            if (loc.seg != 0u || off >= 256u)
                return;
            legacy_cfg_wr32(loc.bus, loc.dev, loc.fn, static_cast<uint8_t>(off), val);
        }

        void cfg_wr16(bdf loc, uint16_t off, uint16_t val) noexcept {
            if (loc.dev >= 32u || loc.fn >= 8u || off >= 4096u || (off & 1u) != 0u)
                return;
            if (volatile uint8_t *base = ecam_bus_va(loc.seg, loc.bus)) {
                const size_t idx = (static_cast<size_t>(loc.dev) << 15u) |
                                   (static_cast<size_t>(loc.fn) << 12u) | static_cast<size_t>(off);
                *reinterpret_cast<volatile uint16_t *>(base + idx) = val;
                return;
            }
            if (loc.seg != 0u || off >= 256u)
                return;
            legacy_cfg_wr16(loc.bus, loc.dev, loc.fn, static_cast<uint8_t>(off), val);
        }

        bool host_resv(bdf loc) noexcept {
            if (krnl::acpi::has_rmrr(loc.seg, loc.bus, loc.dev, loc.fn))
                return true;
            const uint32_t id = cfg_rd32(loc, 0x00u);
            if (id != 0xffffffffu && (id & 0xffffu) != 0xffffu) {
                const uint8_t cls = static_cast<uint8_t>((cfg_rd32(loc, 0x08u) >> 24u) & 0xffu);
                const uint8_t hdr = static_cast<uint8_t>((cfg_rd32(loc, 0x0cu) >> 16u) & 0x7fu);
                if (cls == 0x06u || hdr != 0u)
                    return true;
            }
#if !defined(SYLE_DEV_STANDALONE_TEST) && defined(SYLE_KERNEL)
            if (loc.seg == 0u) {
                host_block_controller boot_ctrl{};
                if (host_block_boot_controller(&boot_ctrl) &&
                    boot_ctrl.bus == loc.bus && boot_ctrl.device == loc.dev && boot_ctrl.function == loc.fn)
                    return true;
            }
#endif
            return false;
        }

        // Currently scans PCI segment 0, bus 0 (all 32 devices, multi-function aware via header type bit 7).
        uint32_t scan(desc *out, uint32_t max_cnt) noexcept {
            if (!out || max_cnt == 0u)
                return 0u;
            uint32_t found = 0u;
            for (uint8_t dev = 0u; dev < 32u && found < max_cnt; ++dev) {
                const bdf base_loc{0u, 0u, dev, 0u};
                const uint32_t id0 = cfg_rd32(base_loc, 0x00u);
                if (id0 == 0xffffffffu || (id0 & 0xffffu) == 0xffffu)
                    continue;
                const uint8_t hdr0 = static_cast<uint8_t>((cfg_rd32(base_loc, 0x0cu) >> 16u) & 0xffu);
                const uint8_t fn_limit = (hdr0 & 0x80u) ? 8u : 1u;
                for (uint8_t f = 0u; f < fn_limit && found < max_cnt; ++f) {
                    const bdf loc{0u, 0u, dev, f};
                    const uint32_t id = (f == 0u) ? id0 : cfg_rd32(loc, 0x00u);
                    if (id == 0xffffffffu || (id & 0xffffu) == 0xffffu)
                        continue;
                    desc d{};
                    d.loc = loc;
                    d.vid = static_cast<uint16_t>(id & 0xffffu);
                    d.did = static_cast<uint16_t>(id >> 16u);
                    d.cls = cfg_rd32(loc, 0x08u) >> 8u;
                    d.hdr = static_cast<uint8_t>((cfg_rd32(loc, 0x0cu) >> 16u) & 0x7fu);
                    d.has_msi = pci_find_cap(loc, 0x05u) != 0u;
                    d.has_msix = pci_find_cap(loc, 0x11u) != 0u;
                    d.host_resv = host_resv(loc);
                    d.dma_ok = !d.host_resv && krnl::mem::dma::supported({loc.bus, loc.dev, loc.fn});
                    out[found++] = d;
                }
            }
            return found;
        }

        bool fn::acquire(bdf loc) noexcept {
            if (_held || loc.dev >= 32u || loc.fn >= 8u)
                return false;
            const uint32_t id = cfg_rd32(loc, 0x00u);
            if (id == 0xffffffffu || (id & 0xffffu) == 0xffffu)
                return false;
            _loc = loc;
            _saved_cmd = static_cast<uint16_t>(cfg_rd32(loc, 0x04u) & 0xffffu);
            _msi_cap = pci_find_cap(loc, 0x05u);
            _msix_cap = pci_find_cap(loc, 0x11u);
            _pm_cap = pci_find_cap(loc, 0x01u);
            _held = true;
            return true;
        }

        bool fn::quiesce(uint32_t polls) noexcept {
            if (!_held)
                return false;
            // Wake to D0 if PM capability reports a low-power state.
            if (_pm_cap && _pm_cap <= 0xf8u) {
                const uint16_t pmcsr_off = static_cast<uint16_t>(_pm_cap + 4u);
                const uint16_t pmcsr = cfg_rd16(_loc, pmcsr_off);
                if ((pmcsr & 3u) != 0u) {
                    cfg_wr16(_loc, pmcsr_off, static_cast<uint16_t>(pmcsr & ~0x8003u));
                    if ((cfg_rd16(_loc, pmcsr_off) & 3u) != 0u)
                        return false;
                }
            }
            // Disable MSI and mask+disable MSI-X before clearing Bus Master.
            if (_msi_cap && _msi_cap <= 0xfcu) {
                const uint16_t off = static_cast<uint16_t>(_msi_cap + 2u);
                cfg_wr16(_loc, off, static_cast<uint16_t>(cfg_rd16(_loc, off) & ~1u));
            }
            if (_msix_cap && _msix_cap <= 0xfcu) {
                const uint16_t off = static_cast<uint16_t>(_msix_cap + 2u);
                const uint16_t ctl = cfg_rd16(_loc, off);
                cfg_wr16(_loc, off, static_cast<uint16_t>((ctl | 0x4000u) & ~0x8000u));
            }
            // Disable Bus Master and I/O Space, mask legacy INTx, keep Memory Space decodable.
            cfg_wr16(_loc, 0x04u, 0x0402u);
            if ((cfg_rd16(_loc, 0x04u) & 7u) != 2u ||
                (_msi_cap && _msi_cap <= 0xfcu && (cfg_rd16(_loc, static_cast<uint16_t>(_msi_cap + 2u)) & 1u) != 0u) ||
                (_msix_cap && _msix_cap <= 0xfcu &&
                 (cfg_rd16(_loc, static_cast<uint16_t>(_msix_cap + 2u)) & 0xc000u) != 0x4000u))
                return false;
            // Poll PCIe Device Status Transactions Pending bit (cap 0x10, +10, bit 5) until clear.
            const uint8_t pcie_cap = pci_find_cap(_loc, 0x10u);
            if (pcie_cap > 0xf4u)
                return false;
            if (pcie_cap) {
                uint32_t poll = 0u;
                while ((cfg_rd16(_loc, static_cast<uint16_t>(pcie_cap + 10u)) & 0x0020u) != 0u) {
                    if (++poll >= polls)
                        return false;
                    __asm__ volatile("pause" ::: "memory");
                }
            }
            return true;
        }

        bool fn::probe_bars(bar (&out)[6]) noexcept {
            if (!_held)
                return false;
            for (unsigned i = 0u; i < 6u; ++i)
                out[i] = {};
            const uint16_t orig_cmd = static_cast<uint16_t>(cfg_rd32(_loc, 0x04u) & 0xffffu);
            cfg_wr16(_loc, 0x04u, static_cast<uint16_t>(orig_cmd & ~0x0003u));
            for (unsigned i = 0u; i < 6u; ++i) {
                const uint16_t reg = static_cast<uint16_t>(0x10u + i * 4u);
                const uint32_t orig_lo = cfg_rd32(_loc, reg);
                cfg_wr32(_loc, reg, 0xffffffffu);
                const uint32_t mask_lo = cfg_rd32(_loc, reg);
                cfg_wr32(_loc, reg, orig_lo);
                if (mask_lo == 0u || mask_lo == 0xffffffffu)
                    continue;
                if ((orig_lo & 1u) != 0u) {
                    const uint32_t sz = (~(mask_lo & ~3u) + 1u) & 0xffffu;
                    out[i] = {orig_lo & ~UINT64_C(3), sz, orig_lo & 3u, true, false};
                    continue;
                }
                const bool wide = ((orig_lo >> 1u) & 3u) == 2u && (i + 1u < 6u);
                uint64_t addr = orig_lo & ~UINT64_C(0xf);
                uint64_t mask = mask_lo & ~UINT64_C(0xf);
                if (wide) {
                    const uint16_t reg_hi = static_cast<uint16_t>(reg + 4u);
                    const uint32_t orig_hi = cfg_rd32(_loc, reg_hi);
                    cfg_wr32(_loc, reg_hi, 0xffffffffu);
                    const uint32_t mask_hi = cfg_rd32(_loc, reg_hi);
                    cfg_wr32(_loc, reg_hi, orig_hi);
                    addr |= static_cast<uint64_t>(orig_hi) << 32u;
                    mask |= static_cast<uint64_t>(mask_hi) << 32u;
                } else {
                    mask |= UINT64_C(0xffffffff00000000);
                }
                const uint64_t sz = ~mask + 1u;
                out[i] = {addr, sz, orig_lo & 0xfu, false, wide};
                if (wide)
                    ++i;
            }
            cfg_wr16(_loc, 0x04u, orig_cmd);
            return true;
        }

        bool fn::restore() noexcept {
            if (!_held)
                return true;
            cfg_wr16(_loc, 0x04u, _saved_cmd);
            _held = false;
            _loc = {};
            _saved_cmd = 0u;
            _msi_cap = 0u;
            _msix_cap = 0u;
            _pm_cap = 0u;
            return true;
        }

        uint32_t fn::rd32(uint16_t off) const noexcept {
            return _held ? cfg_rd32(_loc, off) : 0xffffffffu;
        }

        void fn::wr32(uint16_t off, uint32_t val) noexcept {
            if (_held)
                cfg_wr32(_loc, off, val);
        }

        void fn::wr16(uint16_t off, uint16_t val) noexcept {
            if (_held)
                cfg_wr16(_loc, off, val);
        }

    }  // namespace pci

}  // namespace krnl::dev

extern "C" {
#include "mem_bridge.h"

uint64_t krnl_dev_alloc_page(void) {
    return krnl::mem::alloc().pa.val;
}

uint64_t krnl_dev_alloc_page_below(uint64_t limit) {
    return krnl::mem::alloc_below(limit).pa.val;
}

int krnl_dev_free_page(uint64_t pa) {
    return krnl::mem::free(krnl::mem::hpa{pa}) ? 1 : 0;
}

void *krnl_dev_phys_to_virt(uint64_t pa) {
    return krnl::mem::view(krnl::mem::hpa{pa}).get();
}

void *krnl_dev_map_mmio(uint64_t pa, size_t size) {
    return krnl::mem::pgt::mmio(pa, size, krnl::mem::pgt::cache::uc).get();
}

int krnl_dev_page_rw_wb(uint64_t pa) {
    return krnl::mem::pgt::is_wb(krnl::mem::hpa{pa}) ? 1 : 0;
}
}
