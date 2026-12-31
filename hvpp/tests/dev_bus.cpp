#include <cassert>
#include <cstdio>
#include <cstdint>

#include "../vm/bus.hpp"
#include "../vm/bus_binding.hpp"
#include "../vm/devices/fw_devs.hpp"

constinit syle::bus g_constinit_bus;

namespace {

    struct mock_dev {
            uint64_t pio_val{0x12345678u};
            uint64_t mmio_val{0xdeadbeefcafebabeULL};
            uint32_t pci_val{0x80861237u};
            unsigned pio_calls{};
            unsigned mmio_calls{};
            unsigned pci_calls{};
            unsigned tick_calls{};
            unsigned close_calls{};
            bool fail_tick{};
            bool fail_close{};
            bool irq_pending{};
            uint8_t irq_vec{0x41u};
            uint8_t irq_dest{2u};
    };

    bool mock_pio(void *raw, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.pio_calls;
        if (port == 0x501u && width == 1u)
            return false;
        if (write) {
            d.pio_val = val;
        } else {
            val = d.pio_val;
        }
        return true;
    }

    bool mock_mmio(void *raw, uint64_t, uint8_t, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.mmio_calls;
        if (write) {
            d.mmio_val = val;
        } else {
            val = d.mmio_val;
        }
        return true;
    }

    bool mock_pci(void *raw, uint8_t, uint16_t, uint8_t, bool write, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.pci_calls;
        if (write) {
            d.pci_val = static_cast<uint32_t>(val);
        } else {
            val = d.pci_val;
        }
        return true;
    }

    bool mock_tick(void *raw, uint64_t) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.tick_calls;
        return !d.fail_tick;
    }

    bool mock_poll_irq(void *raw, uint8_t &vec, uint8_t &dest) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        if (!d.irq_pending)
            return false;
        vec = d.irq_vec;
        dest = d.irq_dest;
        d.irq_pending = false;
        return true;
    }

    bool mock_try_close(void *raw) noexcept {
        auto &d = *static_cast<mock_dev *>(raw);
        ++d.close_calls;
        return !d.fail_close;
    }

    constexpr syle::dev_ops kMockOps{mock_pio, mock_mmio, mock_pci, mock_tick, mock_poll_irq, mock_try_close};

}  // namespace

int main() {
    // 1. Constinit bus starts empty.
    assert(g_constinit_bus.pio_count() == 0);
    assert(g_constinit_bus.mmio_count() == 0);
    assert(g_constinit_bus.pci_count() == 0);
    assert(g_constinit_bus.device_count() == 0);
    assert(!g_constinit_bus.tick_failed());

    // 2. PIO / MMIO / PCI registration, overlap rejection, boundary checks, and unregistration.
    syle::bus b;
    mock_dev dev{};
    assert(!b.register_pio(0x500u, 0u, &dev, &kMockOps));
    assert(!b.register_pio(0xffffu, 2u, &dev, &kMockOps));
    assert(!b.register_pio(0x500u, 4u, &dev, nullptr));
    assert(b.register_pio(0x500u, 4u, &dev, &kMockOps));
    assert(b.pio_count() == 1);
    assert(!b.register_pio(0x502u, 4u, &dev, &kMockOps));  // overlap rejected
    assert(!b.register_pio(0x4ffu, 2u, &dev, &kMockOps));  // overlap rejected

    uint64_t val = 0xaa55u;
    assert(b.pio(0x500u, 2u, true, val));
    assert(dev.pio_val == 0xaa55u && dev.pio_calls == 1);
    val = 0;
    assert(b.pio(0x500u, 2u, false, val) && val == 0xaa55u);
    // Straddling access past end of registered range must fail without mutating val.
    val = 0x77u;
    assert(!b.pio(0x503u, 2u, false, val) && val == 0x77u);
    // Device-rejected access preserves caller value.
    val = 0x99u;
    assert(!b.pio(0x501u, 1u, false, val) && val == 0x99u);
    assert(b.unregister_pio(0x500u, 4u, &dev) && b.pio_count() == 0);

    // MMIO including top-of-address-space overflow guard.
    assert(!b.register_mmio(UINT64_MAX - 2u, 4u, &dev, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &dev, &kMockOps));
    assert(!b.register_mmio(UINT64_C(0xfee00fff), 0x10u, &dev, &kMockOps));  // overlap
    val = 0;
    assert(b.mmio(UINT64_C(0xfee00010), 8u, false, val) && val == 0xdeadbeefcafebabeULL);
    val = 0x1122334455667788ULL;
    assert(b.mmio(UINT64_C(0xfee00010), 8u, true, val) && dev.mmio_val == 0x1122334455667788ULL);
    assert(!b.mmio(UINT64_C(0xfee00ffc), 8u, false, val));  // straddles end
    assert(b.unregister_mmio(UINT64_C(0xfee00000), 0x1000u, &dev) && b.mmio_count() == 0);

    // PCI config slot registration & access.
    assert(!b.register_pci(32u, &dev, &kMockOps));
    assert(b.register_pci(3u, &dev, &kMockOps) && b.pci_count() == 1);
    assert(!b.register_pci(3u, &dev, &kMockOps));  // duplicate
    val = 0;
    assert(b.pci_cfg(3u, 0u, 4u, false, val) && val == 0x80861237u);
    val = 0x12345678u;
    assert(b.pci_cfg(3u, 4u, 4u, true, val) && dev.pci_val == 0x12345678u);
    assert(b.unregister_pci(3u, &dev) && b.pci_count() == 0);

    // 3. Firmware stubs pack: Port 92, CPUHP absent, TPM absent + atomic rollback on conflict.
    assert(syle::vm_devices::register_firmware_stubs(b));
    assert(b.pio_count() == 3 && b.mmio_count() == 1);

    // Port 92: read yields 0x02 in low byte preserving high bytes; write accepts only 0x02.
    val = UINT64_C(0x12345600);
    assert(b.pio(0x92u, 1u, false, val) && val == UINT64_C(0x12345602));
    val = 2u;
    assert(b.pio(0x92u, 1u, true, val));
    val = 3u;
    assert(!b.pio(0x92u, 1u, true, val));

    // CPUHP absent: 0xaf00 read=0xffffffff, write=0; 0xaf05 write=0.
    val = 0;
    assert(b.pio(0xaf00u, 4u, false, val) && val == UINT64_C(0xffffffff));
    val = 0;
    assert(b.pio(0xaf00u, 4u, true, val));
    val = 1;
    assert(!b.pio(0xaf00u, 4u, true, val));
    val = 0;
    assert(b.pio(0xaf05u, 1u, true, val));
    assert(!b.pio(0xaf05u, 1u, false, val));

    // TPM absent: 0xfed40000 1-byte read returns 0xff; write rejected.
    val = 0;
    assert(b.mmio(UINT64_C(0xfed40000), 1u, false, val) && val == UINT64_C(0xff));
    assert(!b.mmio(UINT64_C(0xfed40000), 1u, true, val));

    // Atomic rollback: pre-occupy TPM MMIO and verify register_firmware_stubs leaves PIO clean.
    syle::vm_devices::unregister_firmware_stubs(b);
    assert(b.pio_count() == 0 && b.mmio_count() == 0);
    assert(b.register_mmio(UINT64_C(0xfed40000), 1u, &dev, &kMockOps));
    assert(!syle::vm_devices::register_firmware_stubs(b));
    assert(b.pio_count() == 0 && b.mmio_count() == 1);
    assert(b.unregister_mmio(UINT64_C(0xfed40000), 1u, &dev));

    // Custom plat_conf firmware stubs: port92, cpuhp, and TPM MMIO follow bus platform_config().
    {
        syle::bus cb;
        syle::vm_devices::plat_conf cfg{};
        cfg.lapic_base = UINT64_C(0xfef00000);
        cfg.ioapic_base = UINT64_C(0xfec20000);
        cfg.hpet_base = UINT64_C(0xfed20000);
        cfg.tpm_mmio_base = UINT64_C(0xfed50000);
        cfg.port92_port = 0x94u;
        cfg.cpuhp_base_port = 0xaf10u;
        cfg.cpuhp_cmd_port = 0xaf15u;
        assert(cfg.valid());
        assert(cb.set_platform_config(cfg));
        assert(syle::vm_devices::register_firmware_stubs(cb));

        uint64_t cval = 0u;
        assert(cb.pio_tx(0x92u, 1u, false, cval) == syle::io_status::rejected);
        assert(cb.pio_tx(0xaf00u, 4u, false, cval) == syle::io_status::rejected);
        assert(cb.pio_tx(0xaf05u, 1u, true, cval) == syle::io_status::rejected);
        assert(cb.mmio_tx(UINT64_C(0xfed40000), 1u, false, cval) == syle::io_status::rejected);

        assert(cb.pio_tx(cfg.port92_port, 1u, false, cval) == syle::io_status::ok && cval == 0x02u);
        assert(cb.pio_tx(cfg.cpuhp_base_port, 4u, false, cval) == syle::io_status::ok && cval == 0xffffffffu);
        cval = 0u;
        assert(cb.pio_tx(cfg.cpuhp_cmd_port, 1u, true, cval) == syle::io_status::ok);
        assert(cb.mmio_tx(cfg.tpm_mmio_base, 1u, false, cval) == syle::io_status::ok && cval == 0xffu);

        syle::vm_devices::unregister_firmware_stubs(cb);
        assert(cb.pio_count() == 0 && cb.mmio_count() == 0);
    }

    // 4. Device lifecycle: poll_irq, tick fail-closed latching, and fail-closed try_close_all retention/retry.
    assert(b.register_device(&dev, &kMockOps) && b.device_count() == 1);
    assert(!b.register_device(&dev, &kMockOps));  // duplicate
    dev.irq_pending = true;
    uint8_t vec = 0, dest = 0;
    assert(b.poll_irq(vec, dest) && vec == 0x41u && dest == 2u);
    assert(!b.poll_irq(vec, dest));

    b.tick(1000u);
    assert(dev.tick_calls == 1 && !b.tick_failed());
    dev.fail_tick = true;
    b.tick(2000u);
    assert(dev.tick_calls == 2 && b.tick_failed());
    // Sticky tick fault suppresses further ticks and IRQ polls.
    dev.fail_tick = false;
    dev.irq_pending = true;
    b.tick(3000u);
    assert(dev.tick_calls == 2 && !b.poll_irq(vec, dest));

    // Fail-closed try_close_all retains failing device + its routes until retry,
    // immediately removes routes of closed devices, and clears route-only entries once all close.
    mock_dev peer{};
    assert(b.register_device(&peer, &kMockOps) && b.device_count() == 2);
    assert(b.register_pio(0x500u, 4u, &dev, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &dev, &kMockOps));
    assert(b.register_pci(3u, &dev, &kMockOps));
    assert(b.register_pio(0x510u, 4u, &peer, &kMockOps));
    assert(b.register_mmio(UINT64_C(0xfee10000), 0x1000u, &peer, &kMockOps));
    assert(b.register_pci(4u, &peer, &kMockOps));
    assert(syle::vm_devices::register_firmware_stubs(b));

    dev.fail_close = true;
    assert(!b.try_close_all() && b.device_count() == 1 && dev.close_calls == 1 && peer.close_calls == 1);
    // Peer closed: its routes are gone; dev failed close: its routes remain for retry.
    const unsigned pio_before = dev.pio_calls;
    const unsigned mmio_before = dev.mmio_calls;
    const unsigned pci_before = dev.pci_calls;
    val = 0;
    assert(b.pio(0x500u, 4u, false, val) && dev.pio_calls == pio_before + 1);
    assert(b.mmio(UINT64_C(0xfee00000), 4u, false, val) && dev.mmio_calls == mmio_before + 1);
    assert(b.pci_cfg(3u, 0u, 4u, false, val) && dev.pci_calls == pci_before + 1);
    assert(!b.pio(0x510u, 4u, false, val) && peer.pio_calls == 0);
    assert(!b.mmio(UINT64_C(0xfee10000), 4u, false, val) && peer.mmio_calls == 0);
    assert(!b.pci_cfg(4u, 0u, 4u, false, val) && peer.pci_calls == 0);

    // Retry succeeds: dev and all remaining routes (including firmware stubs) are cleared.
    dev.fail_close = false;
    assert(b.try_close_all() && b.device_count() == 0 && dev.close_calls == 2);
    assert(b.pio_count() == 0 && b.mmio_count() == 0 && b.pci_count() == 0);
    assert(!b.pio(0x500u, 4u, false, val) && dev.pio_calls == pio_before + 1);
    assert(!b.mmio(UINT64_C(0xfee00000), 4u, false, val) && dev.mmio_calls == mmio_before + 1);
    assert(!b.pci_cfg(3u, 0u, 4u, false, val) && dev.pci_calls == pci_before + 1);

    // 5. PCI config fail-closed boundary checks (invalid dev, width 8, misaligned, OOB, unregistered).
    {
        syle::bus pb;
        mock_dev pdev{};
        assert(pb.register_pci(2u, &pdev, &kMockOps));
        uint64_t pval = 0x55aa1234u;
        assert(!pb.pci_cfg(32u, 0u, 4u, false, pval) && pval == 0x55aa1234u);
        assert(!pb.pci_cfg(2u, 0u, 8u, false, pval) && pval == 0x55aa1234u);
        assert(!pb.pci_cfg(2u, 1u, 2u, false, pval) && pval == 0x55aa1234u);
        assert(!pb.pci_cfg(2u, 2u, 4u, false, pval) && pval == 0x55aa1234u);
        assert(!pb.pci_cfg(2u, 4094u, 4u, false, pval) && pval == 0x55aa1234u);
        assert(!pb.pci_cfg(5u, 0u, 4u, false, pval) && pval == 0x55aa1234u);
        assert(pdev.pci_calls == 0u);
        assert(pb.try_close_all());
    }

    // 6. Multi-step caller registration rollback on final-step conflict.
    {
        syle::bus rb;
        mock_dev blocker{}, cand{};
        assert(rb.register_pci(7u, &blocker, &kMockOps));
        assert(rb.register_pio(0x600u, 4u, &cand, &kMockOps));
        assert(rb.register_mmio(UINT64_C(0xfed10000), 0x1000u, &cand, &kMockOps));
        assert(rb.register_device(&cand, &kMockOps));
        if (!rb.register_pci(7u, &cand, &kMockOps)) {
            assert(rb.unregister_device(&cand, &kMockOps));
            assert(rb.unregister_mmio(UINT64_C(0xfed10000), 0x1000u, &cand));
            assert(rb.unregister_pio(0x600u, 4u, &cand));
        }
        assert(rb.pio_count() == 0u && rb.mmio_count() == 0u && rb.device_count() == 0u && rb.pci_count() == 1u);
        assert(rb.try_close_all());
    }

    // 7. Full-capacity out-of-order try_close_all failure/retry -> full-capacity slot reuse.
    {
        syle::bus fb;
        mock_dev devs[syle::bus::kMaxDevices]{};
        for (size_t i = 0; i < syle::bus::kMaxDevices; ++i) {
            assert(fb.register_device(&devs[i], &kMockOps));
            assert(fb.register_pio(static_cast<uint16_t>(0x1000u + i * 8u), 4u, &devs[i], &kMockOps));
            assert(fb.register_pci(static_cast<uint8_t>(i), &devs[i], &kMockOps));
            if (i < syle::bus::kMaxMmioRanges)
                assert(fb.register_mmio(UINT64_C(0xe0000000) + i * 0x1000u, 0x1000u, &devs[i], &kMockOps));
        }
        assert(fb.device_count() == syle::bus::kMaxDevices);
        assert(fb.pio_count() == syle::bus::kMaxPioRanges);
        assert(fb.mmio_count() == syle::bus::kMaxMmioRanges);
        assert(fb.pci_count() == syle::bus::kMaxPciDevs);

        // Fail out-of-order middle slots: 3, 11, 19, 27
        devs[3].fail_close = devs[11].fail_close = devs[19].fail_close = devs[27].fail_close = true;
        assert(!fb.try_close_all());
        assert(fb.device_count() == 4u && fb.pio_count() == 4u && fb.mmio_count() == 3u && fb.pci_count() == 4u);

        // Release in out-of-order steps
        devs[19].fail_close = devs[3].fail_close = false;
        assert(!fb.try_close_all());
        assert(fb.device_count() == 2u && fb.pio_count() == 2u && fb.mmio_count() == 1u && fb.pci_count() == 2u);

        devs[27].fail_close = devs[11].fail_close = false;
        assert(fb.try_close_all());
        assert(fb.device_count() == 0u && fb.pio_count() == 0u && fb.mmio_count() == 0u && fb.pci_count() == 0u);

        // Full-capacity re-registration must succeed after out-of-order retry
        for (size_t i = 0; i < syle::bus::kMaxDevices; ++i) {
            assert(fb.register_device(&devs[i], &kMockOps));
            assert(fb.register_pio(static_cast<uint16_t>(0x2000u + i * 8u), 4u, &devs[i], &kMockOps));
            assert(fb.register_pci(static_cast<uint8_t>(i), &devs[i], &kMockOps));
            if (i < syle::bus::kMaxMmioRanges)
                assert(fb.register_mmio(UINT64_C(0xe1000000) + i * 0x1000u, 0x1000u, &devs[i], &kMockOps));
        }
        assert(fb.device_count() == syle::bus::kMaxDevices);
        assert(fb.pio_count() == syle::bus::kMaxPioRanges);
        assert(fb.mmio_count() == syle::bus::kMaxMmioRanges);
        assert(fb.pci_count() == syle::bus::kMaxPciDevs);
        assert(fb.try_close_all());
    }

    // 5. Three-state io_status, two-phase staged PIO, legacy bool fail-closed & fw_devs explicit rejected
    {
        struct staged_dev {
            uint64_t live_reg{0x11u};
            uint64_t pending_reg{0u};
            bool has_pending{};
            unsigned publish_calls{};
            unsigned discard_calls{};
            syle::io_status next_status{syle::io_status::ok};
        } sdev{};

        auto pio_stage_fn = [](void *ctx, uint16_t port, uint8_t width, bool wr, uint64_t &val,
                               uint64_t &token) noexcept -> syle::io_status {
            auto &d = *static_cast<staged_dev *>(ctx);
            if (d.next_status != syle::io_status::ok)
                return d.next_status;
            if (port != 0x500u || width != 1u)
                return syle::io_status::rejected;
            if (wr) {
                d.pending_reg = val & 0xffu;
            } else {
                val = d.live_reg;
                d.pending_reg = (d.live_reg + 1u) & 0xffu;
            }
            d.has_pending = true;
            token = 0x5a5au;
            return syle::io_status::ok;
        };
        auto pio_commit_fn = [](void *ctx, uint64_t token, bool publish) noexcept {
            auto &d = *static_cast<staged_dev *>(ctx);
            assert(token == 0x5a5au && d.has_pending);
            d.has_pending = false;
            if (publish) {
                d.live_reg = d.pending_reg;
                ++d.publish_calls;
            } else {
                ++d.discard_calls;
            }
        };

        syle::dev_ops bad_stage_only{};
        bad_stage_only.pio_stage = pio_stage_fn;
        syle::dev_ops bad_commit_only{};
        bad_commit_only.pio_commit = pio_commit_fn;
        syle::dev_ops staged_ops{};
        staged_ops.pio_stage = pio_stage_fn;
        staged_ops.pio_commit = pio_commit_fn;

        syle::bus sb{};
        assert(!sb.register_pio(0x500u, 2u, &sdev, &bad_stage_only));
        assert(!sb.register_pio(0x500u, 2u, &sdev, &bad_commit_only));
        assert(sb.register_pio(0x500u, 2u, &sdev, &staged_ops));

        syle::bus::staged_pio tx{};
        bool used_staging = false;
        uint64_t val = 0x77u;
        assert(sb.pio_stage(0x500u, 1u, true, val, tx, used_staging) == syle::io_status::ok);
        assert(used_staging && tx.active && sdev.live_reg == 0x11u);
        sb.pio_finish(tx, false);
        assert(!tx.active && sdev.live_reg == 0x11u && sdev.discard_calls == 1u && sdev.publish_calls == 0u);

        assert(sb.pio_stage(0x500u, 1u, true, val, tx, used_staging) == syle::io_status::ok);
        sb.pio_finish(tx, true);
        assert(!tx.active && sdev.live_reg == 0x77u && sdev.publish_calls == 1u);

        val = 0u;
        assert(sb.pio_tx(0x500u, 1u, false, val) == syle::io_status::ok);
        assert(val == 0x77u && sdev.live_reg == 0x78u && sdev.publish_calls == 2u);

        sdev.next_status = syle::io_status::fault;
        assert(sb.pio_stage(0x500u, 1u, false, val, tx, used_staging) == syle::io_status::fault);
        sdev.next_status = syle::io_status::rejected;
        assert(sb.pio_tx(0x500u, 1u, false, val) == syle::io_status::rejected);

        // Legacy bool-only callbacks returning false must fail-closed as io_status::fault
        syle::dev_ops legacy_bool_ops{};
        legacy_bool_ops.pio = [](void *, uint16_t, uint8_t, bool, uint64_t &) noexcept -> bool { return false; };
        legacy_bool_ops.mmio = [](void *, uint64_t, uint8_t, bool, uint64_t &) noexcept -> bool { return false; };
        assert(sb.register_pio(0x600u, 2u, nullptr, &legacy_bool_ops));
        assert(sb.register_mmio(UINT64_C(0xe3000000), 0x1000u, nullptr, &legacy_bool_ops));
        assert(sb.pio_tx(0x600u, 1u, false, val) == syle::io_status::fault);
        assert(sb.mmio_tx(UINT64_C(0xe3000000), 4u, false, val) == syle::io_status::fault);

        // Firmware stubs return explicit io_status::rejected on unsupported accesses
        assert(syle::vm_devices::register_firmware_stubs(sb));
        uint64_t bad_fw = 0xffu;
        assert(sb.pio_tx(0x92u, 1u, true, bad_fw) == syle::io_status::rejected);
        assert(sb.mmio_tx(UINT64_C(0xfed40000), 1u, true, bad_fw) == syle::io_status::rejected);
        // mmio_tx callbacks distinguish ok / rejected / fault through bus::mmio_tx
        struct mmio_tx_dev {
            syle::io_status next{syle::io_status::ok};
            uint64_t reg{0x1234u};
        } mdev{};
        syle::dev_ops mmio_tx_ops{};
        mmio_tx_ops.mmio_tx = [](void *ctx, uint64_t, uint8_t width, bool wr, uint64_t &v) noexcept -> syle::io_status {
            auto &d = *static_cast<mmio_tx_dev *>(ctx);
            if (d.next != syle::io_status::ok)
                return d.next;
            if (width != 4u)
                return syle::io_status::rejected;
            if (wr)
                d.reg = v;
            else
                v = d.reg;
            return syle::io_status::ok;
        };
        assert(sb.register_mmio(UINT64_C(0xe4000000), 0x1000u, &mdev, &mmio_tx_ops));
        uint64_t mv = 0u;
        assert(sb.mmio_tx(UINT64_C(0xe4000000), 1u, false, mv) == syle::io_status::rejected);
        assert(sb.mmio_tx(UINT64_C(0xe4000000), 4u, false, mv) == syle::io_status::ok && mv == 0x1234u);
        mdev.next = syle::io_status::fault;
        assert(sb.mmio_tx(UINT64_C(0xe4000000), 4u, false, mv) == syle::io_status::fault);
        assert(sb.try_close_all());
    }

    std::puts("dev_bus: table-driven PIO/MMIO/PCI, firmware stubs rollback, tick fault latch and fail-closed close PASS");
    return 0;
}
