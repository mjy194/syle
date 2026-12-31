#define SYLE_KERNEL 1
#include "../mach/host_runtime.hpp"
#include "../vm/bus.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
    constexpr uint64_t kRamBase = 0x100000u;
    constexpr uint64_t kRamSize = 0x40000u;  // 256 KiB simulated guest RAM
    uint8_t g_guest_ram[kRamSize]{};
    bool g_fail_gpa_write = false;
    unsigned g_gpa_write_calls = 0u;
    unsigned g_gpa_read_calls = 0u;

    uint32_t bswap32_t(uint32_t x) noexcept {
        return ((x & 0xffu) << 24) | ((x & 0xff00u) << 8) | ((x >> 8) & 0xff00u) | ((x >> 24) & 0xffu);
    }

    uint64_t bswap64_t(uint64_t x) noexcept {
        return (static_cast<uint64_t>(bswap32_t(static_cast<uint32_t>(x))) << 32) |
               bswap32_t(static_cast<uint32_t>(x >> 32));
    }
}  // namespace

// Minimal stubs for symbols referenced by hvpp/mach/host_devs.cpp
namespace syle::mach::detail_rt {
    bool krnl_ram_range_owned(const umach_kernel_runtime &, uint64_t gpa, uint64_t len) noexcept {
        return len > 0u && gpa >= kRamBase && gpa <= kRamBase + kRamSize && len <= (kRamBase + kRamSize) - gpa;
    }

    bool krnl_guest_gpa_rw(void *, uint64_t gpa, void *buf, size_t len, bool write) noexcept {
        if (gpa < kRamBase || gpa > kRamBase + kRamSize || len > (kRamBase + kRamSize) - gpa)
            return false;
        const size_t off = static_cast<size_t>(gpa - kRamBase);
        if (write) {
            ++g_gpa_write_calls;
            if (g_fail_gpa_write)
                return false;
            std::memcpy(g_guest_ram + off, buf, len);
        } else {
            ++g_gpa_read_calls;
            std::memcpy(buf, g_guest_ram + off, len);
        }
        return true;
    }

    uint64_t krnl_host_now_ns(void *) noexcept { return 0u; }

    io_status krnl_pt_guest_pci_cfg(umach_kernel_runtime &, uint8_t, unsigned, uint8_t, bool, uint64_t &) noexcept {
        return io_status::rejected;
    }
}  // namespace syle::mach::detail_rt

extern "C" {
    bool linux_uart_access(struct linux_uart *, unsigned, bool, uint8_t *) { return false; }
    bool linux_uart_irq_level(const struct linux_uart *) { return false; }
    bool vrt_io(struct vrt *, uint16_t, unsigned, bool, uint32_t *) { return false; }
    bool vrt_config(struct vrt *, unsigned, unsigned, bool, uint32_t *) { return false; }
}

namespace syle::vm_devices {
    io_status pc_firmware::handle_reset_port(uint8_t, bool, uint64_t &) noexcept { return io_status::rejected; }
    io_status pc_firmware::handle_pci_cfg(uint8_t, unsigned, uint8_t, bool, uint64_t &) noexcept {
        return io_status::rejected;
    }
    void pc_firmware::set_irq_level(uint8_t, bool) noexcept {}
}  // namespace syle::vm_devices

static void test_fwcfg_two_phase() {
    using namespace syle;
    using namespace syle::mach::detail_rt;

    static umach_kernel_runtime rt{};
    rt.index = 0u;
    std::memset(g_guest_ram, 0xaa, sizeof(g_guest_ram));
    g_fail_gpa_write = false;
    g_gpa_write_calls = 0u;
    g_gpa_read_calls = 0u;

    const auto &fw_ops = krnl_fwcfg_ops();
    assert(fw_ops.pio_stage != nullptr && fw_ops.pio_commit != nullptr && fw_ops.pio_tx == nullptr);

    bus b{};
    assert(b.register_pio(0x510u, 12u, &rt, &fw_ops));

    // 1. Selector write: stage does NOT mutate live selector; discard leaves it untouched; publish commits it.
    bus::staged_pio tx{};
    bool used = false;
    uint64_t val = 0x0000u;  // QEMU signature selector
    rt.fw_cfg_selector = 0x0099u;
    rt.fw_cfg_cursor = 7u;
    assert(b.pio_stage(0x510u, 2u, true, val, tx, used) == io_status::ok && used);
    assert(rt.fw_cfg_selector == 0x0099u && rt.fw_cfg_cursor == 7u);
    b.pio_finish(tx, false);
    assert(rt.fw_cfg_selector == 0x0099u && rt.fw_cfg_cursor == 7u);
    assert(!rt.fw_cfg_stage_active);

    assert(b.pio_stage(0x510u, 2u, true, val, tx, used) == io_status::ok && used);
    b.pio_finish(tx, true);
    assert(rt.fw_cfg_selector == 0x0000u && rt.fw_cfg_cursor == 0u);

    // 2. DMA read: stage MUST NOT write guest RAM (neither target buffer nor descriptor ctl).
    constexpr uint64_t kDescGpa = kRamBase + 0x100u;
    constexpr uint64_t kDstGpa = kRamBase + 0x200u;
    uint32_t ctl_be = bswap32_t((0x0000u << 16) | 0x08u | 0x02u);  // SELECT(0x0000) | READ
    uint32_t len_be = bswap32_t(4u);
    uint64_t addr_be = bswap64_t(kDstGpa);
    std::memcpy(g_guest_ram + 0x100u, &ctl_be, 4u);
    std::memcpy(g_guest_ram + 0x104u, &len_be, 4u);
    std::memcpy(g_guest_ram + 0x108u, &addr_be, 8u);

    val = bswap32_t(static_cast<uint32_t>(kDescGpa));
    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::ok && used);
    // ZERO guest RAM writes during pio_stage!
    assert(g_gpa_write_calls == 0u);
    assert(g_guest_ram[0x200u] == 0xaa);
    assert(std::memcmp(g_guest_ram + 0x100u, &ctl_be, 4u) == 0);

    // Discard commit -> guest RAM still untouched!
    b.pio_finish(tx, false);
    assert(g_gpa_write_calls == 0u);
    assert(g_guest_ram[0x200u] == 0xaa);
    assert(std::memcmp(g_guest_ram + 0x100u, &ctl_be, 4u) == 0);
    assert(rt.fw_cfg_cursor == 0u);

    // Now stage again and publish -> writes "QEMU" and clears descriptor ctl to 0.
    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::ok && used);
    assert(g_gpa_write_calls == 0u);
    b.pio_finish(tx, true);
    assert(g_gpa_write_calls == 2u);
    assert(std::memcmp(g_guest_ram + 0x200u, "QEMU", 4u) == 0);
    uint32_t out_ctl = 0xffffffffu;
    std::memcpy(&out_ctl, g_guest_ram + 0x100u, 4u);
    assert(out_ctl == 0u);
    assert(rt.fw_cfg_cursor == 4u);

    // 3. DMA etc/ramfb write: stage does NOT activate ramfb or touch desc ctl; publish activates ramfb.
    constexpr uint64_t kCfgGpa = kRamBase + 0x300u;
    constexpr uint64_t kFbGpa = kRamBase + 0x1000u;
    uint64_t fb_be = bswap64_t(kFbGpa);
    uint32_t fourcc_be = bswap32_t(0x34325258u);
    uint32_t flags_be = bswap32_t(0u);
    uint32_t w_be = bswap32_t(32u);
    uint32_t h_be = bswap32_t(16u);
    uint32_t stride_be = bswap32_t(32u * 4u);
    std::memcpy(g_guest_ram + 0x300u, &fb_be, 8u);
    std::memcpy(g_guest_ram + 0x308u, &fourcc_be, 4u);
    std::memcpy(g_guest_ram + 0x30cu, &flags_be, 4u);
    std::memcpy(g_guest_ram + 0x310u, &w_be, 4u);
    std::memcpy(g_guest_ram + 0x314u, &h_be, 4u);
    std::memcpy(g_guest_ram + 0x318u, &stride_be, 4u);

    ctl_be = bswap32_t((0x0020u << 16) | 0x08u | 0x10u);  // SELECT(0x0020) | WRITE
    len_be = bswap32_t(28u);
    addr_be = bswap64_t(kCfgGpa);
    std::memcpy(g_guest_ram + 0x100u, &ctl_be, 4u);
    std::memcpy(g_guest_ram + 0x104u, &len_be, 4u);
    std::memcpy(g_guest_ram + 0x108u, &addr_be, 8u);

    const unsigned writes_before = g_gpa_write_calls;
    val = bswap32_t(static_cast<uint32_t>(kDescGpa));
    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::ok && used);
    assert(!rt.ramfb_active && g_gpa_write_calls == writes_before);
    b.pio_finish(tx, false);
    assert(!rt.ramfb_active && g_gpa_write_calls == writes_before);

    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::ok && used);
    b.pio_finish(tx, true);
    assert(rt.ramfb_active && rt.ramfb_addr == kFbGpa && rt.ramfb_width == 32u && rt.ramfb_height == 16u);

    // 4. Static invalid DMA descriptor GPA returns rejected cleanly.
    val = bswap32_t(0x0u);
    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::rejected);
    assert(!rt.fw_cfg_faulted);

    // 5. Unrecoverable GPA write failure during pio_commit latches fw_cfg_faulted (fail-closed).
    ctl_be = bswap32_t((0x0000u << 16) | 0x08u | 0x02u);
    len_be = bswap32_t(4u);
    addr_be = bswap64_t(kDstGpa);
    std::memcpy(g_guest_ram + 0x100u, &ctl_be, 4u);
    std::memcpy(g_guest_ram + 0x104u, &len_be, 4u);
    std::memcpy(g_guest_ram + 0x108u, &addr_be, 8u);
    val = bswap32_t(static_cast<uint32_t>(kDescGpa));
    assert(b.pio_stage(0x518u, 4u, true, val, tx, used) == io_status::ok && used);
    g_fail_gpa_write = true;
    b.pio_finish(tx, true);
    g_fail_gpa_write = false;
    assert(rt.fw_cfg_faulted);
    assert(b.pio_stage(0x514u, 4u, false, val, tx, used) == io_status::fault);
    assert(b.try_close_all());
}

static void test_display_mmio_status() {
    using namespace syle;
    using namespace syle::mach::detail_rt;

    static umach_kernel_runtime rt{};
    alignas(8) uint8_t fb[4096]{};
    const auto &disp_ops = krnl_display_ops();
    assert(disp_ops.mmio_tx != nullptr);

    uint64_t val = 0u;
    // Context / binding mismatches MUST return io_status::fault.
    assert(disp_ops.mmio_tx(nullptr, UINT64_C(0xfd000000), 4u, false, val) == io_status::fault);

    rt.index = 1u;
    rt.display_bound = true;
    rt.framebuffer.valid = 1u;
    rt.framebuffer.base = reinterpret_cast<uint64_t>(fb);
    rt.framebuffer.size = sizeof(fb);
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000), 4u, false, val) == io_status::fault);

    rt.index = 0u;
    rt.display_bound = false;
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000), 4u, false, val) == io_status::fault);

    rt.display_bound = true;
    rt.framebuffer.valid = 0u;
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000), 4u, false, val) == io_status::fault);

    rt.framebuffer.valid = 1u;
    rt.framebuffer.base = 0u;
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000), 4u, false, val) == io_status::fault);

    // Valid binding: invalid width or out-of-bounds GPA MUST return io_status::rejected.
    rt.framebuffer.base = reinterpret_cast<uint64_t>(fb);
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000), 3u, false, val) == io_status::rejected);
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfcffffff), 4u, false, val) == io_status::rejected);
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000000) + sizeof(fb) - 2u, 4u, false, val) == io_status::rejected);

    // Valid write & read -> io_status::ok.
    val = 0x11223344u;
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000010), 4u, true, val) == io_status::ok);
    val = 0u;
    assert(disp_ops.mmio_tx(&rt, UINT64_C(0xfd000010), 4u, false, val) == io_status::ok);
    assert(val == 0x11223344u);
}

int main() {
    test_fwcfg_two_phase();
    test_display_mmio_status();
    std::puts("host_io_tx: fw_cfg two-phase PIO & display mmio_tx status boundaries PASS");
    return 0;
}
