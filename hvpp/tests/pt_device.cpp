#include "../vm/devices/pt_device.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

    struct fake_pt_host {
        uint8_t bar0[0x1000]{};
        uint8_t cfg[256]{};
        unsigned bar_rw_calls{};
        unsigned last_bar_idx{};
        uint64_t last_off{};
        uint8_t last_width{};
        bool last_write{};
        bool fail_bar_rw{};
        unsigned cmd_writes{};
        uint16_t last_cmd{};
        unsigned sync_calls{};
    };

    uint32_t fake_cfg_read32(void *ctx, uint8_t off) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        uint32_t v = 0u;
        std::memcpy(&v, h->cfg + (off & 0xfcu), sizeof(v));
        return v;
    }

    void fake_cfg_write32(void *ctx, uint8_t off, uint32_t val) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        std::memcpy(h->cfg + (off & 0xfcu), &val, sizeof(val));
    }

    void fake_cfg_write16(void *ctx, uint8_t off, uint16_t val) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        std::memcpy(h->cfg + (off & 0xfeu), &val, sizeof(val));
    }

    void fake_on_cmd_write(void *ctx, uint16_t cmd) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        ++h->cmd_writes;
        h->last_cmd = cmd;
    }

    void fake_sync_irqs(void *ctx) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        ++h->sync_calls;
    }

    bool fake_bar_mmio_rw(void *ctx, unsigned bar_idx, uint64_t off, uint8_t width, bool write,
                          uint64_t &val) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        ++h->bar_rw_calls;
        h->last_bar_idx = bar_idx;
        h->last_off = off;
        h->last_width = width;
        h->last_write = write;
        if (h->fail_bar_rw || bar_idx != 0u || off + width > sizeof(h->bar0))
            return false;
        if (write) {
            std::memcpy(h->bar0 + off, &val, width);
        } else {
            val = 0u;
            std::memcpy(&val, h->bar0 + off, width);
        }
        return true;
    }

}  // namespace

int main() {
    fake_pt_host host{};
    // Vendor/Device ID + MSI-X cap at 0x60
    const uint32_t id = 0x12348086u;
    std::memcpy(host.cfg + 0x00u, &id, 4u);
    const uint32_t msix_cap_hdr = 0x00030011u;  // 4 entries (N-1=3), cap ID 0x11
    std::memcpy(host.cfg + 0x60u, &msix_cap_hdr, 4u);

    syle::pt_host_cfg_ops ops{
        &host,
        fake_cfg_read32,
        fake_cfg_write32,
        fake_cfg_write16,
        fake_on_cmd_write,
        fake_sync_irqs,
        fake_bar_mmio_rw,
    };

    syle::pt_device dev{};
    dev.guest_pci_slot = 3u;
    dev.bars[0] = {UINT64_C(0xe0000000), UINT64_C(0xf0000000), 0x1000u, 0u, true, false, false, true};
    dev.msix_phys_count = 4u;
    dev.msix_table_bar = 0u;
    dev.msix_table_off = 0x800u;
    dev.configure_caps(0u, 0x60u, false, true, ops);

    // 1. Non-MSI-X BAR MMIO delegates strictly via bar_mmio_rw callback (1/2/4/8-byte widths).
    uint64_t val = 0x5au;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000010), 1u, true, val, ops));
    assert(host.bar_rw_calls == 1u && host.last_bar_idx == 0u && host.last_off == 0x10u && host.last_width == 1u &&
           host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000010), 1u, false, val, ops));
    assert(val == 0x5au);

    val = 0xa55au;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000014), 2u, true, val, ops));
    assert(host.last_width == 2u && host.last_off == 0x14u && host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000014), 2u, false, val, ops));
    assert(val == 0xa55au);

    val = 0xdeadbeefu;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000018), 4u, true, val, ops));
    assert(host.last_width == 4u && host.last_off == 0x18u && host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000018), 4u, false, val, ops));
    assert(val == 0xdeadbeefu);

    val = UINT64_C(0x1122334455667788);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 8u, true, val, ops));
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 8u, false, val, ops));
    assert(val == UINT64_C(0x1122334455667788));

    // 2. Fail-closed when bar_mmio_rw is null or rejects the access.
    syle::pt_host_cfg_ops no_bar_ops = ops;
    no_bar_ops.bar_mmio_rw = nullptr;
    assert(!dev.handle_bar_mmio(UINT64_C(0xe0000020), 4u, false, val, no_bar_ops));
    host.fail_bar_rw = true;
    assert(!dev.handle_bar_mmio(UINT64_C(0xe0000020), 4u, false, val, ops));
    host.fail_bar_rw = false;

    // 3. MSI-X table window is intercepted inside pt_device (never invokes bar_mmio_rw).
    const unsigned calls_before = host.bar_rw_calls;
    const unsigned syncs_before = host.sync_calls;
    val = 0xfee00000u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000800), 4u, true, val, ops));
    val = 0x45u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000808), 4u, true, val, ops));
    val = 0u;  // unmask vector 0
    assert(dev.handle_bar_mmio(UINT64_C(0xe000080c), 4u, true, val, ops));
    assert(host.bar_rw_calls == calls_before);
    assert(host.sync_calls > syncs_before);

    // Enable MSI-X via guest config write and verify IRQ resolution + snapshot/apply round-trip.
    val = 0x8000u;
    assert(dev.handle_cfg_rw(0x62u, 2u, true, val, ops));
    assert(dev.compute_msix_unmasked_mask(4u) == 1u);
    uint64_t g_addr = 0u;
    uint32_t g_data = 0u;
    assert(dev.resolve_guest_irq(0u, g_addr, g_data));
    assert(g_addr == 0xfee00000u && g_data == 0x45u);

    const auto snap = dev.snapshot_guest_state(0x0018u);
    assert(snap.valid && snap.bdf == 0x0018u);
    dev.reset_guest_state();
    assert(!dev.resolve_guest_irq(0u, g_addr, g_data));
    dev.apply_guest_state(snap, ops);
    assert(dev.resolve_guest_irq(0u, g_addr, g_data));
    assert(g_addr == 0xfee00000u && g_data == 0x45u);

    std::puts("pt_device: BAR MMIO callback delegation, fail-closed checks, MSI-X trap & snapshot PASS");
    return 0;
}
