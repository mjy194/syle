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
        unsigned cfg_write32_calls{};
        unsigned cfg_write16_calls{};
    };

    uint32_t fake_cfg_read32(void *ctx, uint8_t off) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        uint32_t v = 0u;
        std::memcpy(&v, h->cfg + (off & 0xfcu), sizeof(v));
        return v;
    }

    void fake_cfg_write32(void *ctx, uint8_t off, uint32_t val) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        ++h->cfg_write32_calls;
        std::memcpy(h->cfg + (off & 0xfcu), &val, sizeof(val));
    }

    void fake_cfg_write16(void *ctx, uint8_t off, uint16_t val) noexcept {
        auto *h = static_cast<fake_pt_host *>(ctx);
        ++h->cfg_write16_calls;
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
    // Vendor/Device ID + CapList + MSI-X cap at 0x60 (next=0x70) + PM cap at 0x70 (next=0)
    const uint32_t id = 0x12348086u;
    std::memcpy(host.cfg + 0x00u, &id, 4u);
    const uint32_t cmd_sts = 0x00100006u;
    std::memcpy(host.cfg + 0x04u, &cmd_sts, 4u);
    const uint32_t cap_ptr = 0x00000060u;
    std::memcpy(host.cfg + 0x34u, &cap_ptr, 4u);
    const uint32_t msix_cap_hdr = 0x00037011u;  // 4 entries (N-1=3), next=0x70, cap ID 0x11
    std::memcpy(host.cfg + 0x60u, &msix_cap_hdr, 4u);
    const uint32_t pm_cap_hdr = 0x00000001u;  // PM cap ID 0x01, next=0
    std::memcpy(host.cfg + 0x70u, &pm_cap_hdr, 4u);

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
    dev.has_msix_pba = true;
    dev.msix_pba_bar = 0u;
    dev.msix_pba_off = 0x900u;
    dev.configure_caps(0u, 0x60u, false, true, ops);
    assert(dev.pm_cap == 0x70u);

    // 0. BAR placement policy via pci_pt_mapping: rejects overlap & out-of-aperture, accepts disjoint.
    assert(!dev.bar_placement_valid(1u, UINT64_C(0xe0000800), UINT64_C(0xf0001000), 0x1000u, false));
    assert(!dev.bar_placement_valid(1u, UINT64_C(0x10000000), UINT64_C(0xf0001000), 0x1000u, false));
    assert(dev.bar_placement_valid(1u, UINT64_C(0xe0001000), UINT64_C(0xf0001000), 0x1000u, false));

    // 1. Non-MSI-X BAR MMIO delegates strictly via bar_mmio_rw callback (1/2/4/8-byte widths).
    uint64_t val = 0x5au;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000010), 1u, true, val, ops) == syle::io_status::ok);
    assert(host.bar_rw_calls == 1u && host.last_bar_idx == 0u && host.last_off == 0x10u && host.last_width == 1u &&
           host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000010), 1u, false, val, ops) == syle::io_status::ok);
    assert(val == 0x5au);

    val = 0xa55au;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000014), 2u, true, val, ops) == syle::io_status::ok);
    assert(host.last_width == 2u && host.last_off == 0x14u && host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000014), 2u, false, val, ops) == syle::io_status::ok);
    assert(val == 0xa55au);

    val = 0xdeadbeefu;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000018), 4u, true, val, ops) == syle::io_status::ok);
    assert(host.last_width == 4u && host.last_off == 0x18u && host.last_write);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000018), 4u, false, val, ops) == syle::io_status::ok);
    assert(val == 0xdeadbeefu);

    val = UINT64_C(0x1122334455667788);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 8u, true, val, ops) == syle::io_status::ok);
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 8u, false, val, ops) == syle::io_status::ok);
    assert(val == UINT64_C(0x1122334455667788));

    // Static invalid width / unaligned / out-of-bounds return rejected (never fault).
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 3u, false, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000021), 4u, false, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0002000), 4u, false, val, ops) == syle::io_status::rejected);

    // 2. Fail-closed as io_status::fault when bar_mmio_rw is null or fails.
    syle::pt_host_cfg_ops no_bar_ops = ops;
    no_bar_ops.bar_mmio_rw = nullptr;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 4u, false, val, no_bar_ops) == syle::io_status::fault);
    host.fail_bar_rw = true;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000020), 4u, false, val, ops) == syle::io_status::fault);
    host.fail_bar_rw = false;

    // 3. MSI-X table window & PBA are intercepted via pci_pt_mapping (never leak writes to bar_mmio_rw).
    const unsigned calls_before = host.bar_rw_calls;
    const unsigned syncs_before = host.sync_calls;
    // Span straddling MSI-X table start/end or invalid width/alignment returns rejected without touching host BAR.
    assert(dev.handle_bar_mmio(UINT64_C(0xe00007fe), 4u, true, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe000083e), 4u, true, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000800), 1u, true, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000802), 4u, true, val, ops) == syle::io_status::rejected);
    assert(host.bar_rw_calls == calls_before);

    val = 0xfee00000u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000800), 4u, true, val, ops) == syle::io_status::ok);
    val = 0x45u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000808), 4u, true, val, ops) == syle::io_status::ok);
    val = 0u;  // unmask vector 0
    assert(dev.handle_bar_mmio(UINT64_C(0xe000080c), 4u, true, val, ops) == syle::io_status::ok);
    assert(host.bar_rw_calls == calls_before);
    assert(host.sync_calls > syncs_before);

    // PBA interception: read-only, straddle/bad-width rejected.
    host.bar0[0x900] = 0x0au;
    val = 0u;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000900), 4u, false, val, ops) == syle::io_status::ok);
    assert((val & 0xffu) == 0x0au);
    val = 0xffffffffu;
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000900), 4u, true, val, ops) == syle::io_status::ok);
    assert(host.bar0[0x900] == 0x0au);  // PBA write ignored
    assert(dev.handle_bar_mmio(UINT64_C(0xe00008fe), 4u, false, val, ops) == syle::io_status::rejected);
    assert(dev.handle_bar_mmio(UINT64_C(0xe0000900), 1u, false, val, ops) == syle::io_status::rejected);

    // 4. Config write whitelist: allow managed registers (Command/Status/BAR/MSI-X/PMCSR), reject others.
    const unsigned w32_before = host.cfg_write32_calls;
    const unsigned w16_before = host.cfg_write16_calls;
    val = 0xdeadbeefu;
    assert(!dev.handle_cfg_rw(0x30u, 4u, true, val, ops));  // Expansion ROM BAR rejected
    assert(!dev.handle_cfg_rw(0x80u, 4u, true, val, ops));  // Vendor / PCIe offset rejected
    assert(!dev.handle_cfg_rw(0x84u, 2u, true, val, ops));  // Vendor 16-bit offset rejected
    assert(host.cfg_write32_calls == w32_before && host.cfg_write16_calls == w16_before);

    // PMCSR (pm_cap + 4 = 0x74) IS whitelisted (covered by save_cfg/restore_cfg).
    val = 0x00000103u;
    assert(dev.handle_cfg_rw(0x74u, 2u, true, val, ops));
    assert(host.cfg_write16_calls == w16_before + 1u);
    uint16_t pmcsr_written = 0u;
    std::memcpy(&pmcsr_written, host.cfg + 0x74u, 2u);
    assert(pmcsr_written == 0x0103u);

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

    std::puts("pt_device: io_status BAR MMIO, pci_pt_mapping MSI-X/PBA, cfg whitelist & snapshot PASS");
    return 0;
}
