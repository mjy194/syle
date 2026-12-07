#include <cassert>
#include <cstdio>
#include <cstring>

#include "../vm/bus_binding.hpp"
#include "../vm/devices/vdev.hpp"
#include "../vm/vclock.hpp"

namespace {
    struct mock_clock {
            uint64_t ns{1000};
            uint64_t epoch{1};
            bool fail{false};
    };

    bool sample_mock(void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
        auto *m = static_cast<mock_clock *>(ctx);
        if (m->fail)
            return false;
        out_ns = m->ns;
        out_epoch = m->epoch;
        return true;
    }

    struct mock_sink {
            unsigned irq_calls{};
            uint32_t last_gsi{};
            bool last_level{};
    };

    void on_irq(void *ctx, uint32_t gsi, bool level) noexcept {
        auto *s = static_cast<mock_sink *>(ctx);
        ++s->irq_calls;
        s->last_gsi = gsi;
        s->last_level = level;
    }

    struct mock_rip {
            uint64_t rip{0x1000};
            bool fail{false};
    };

    bool commit_rip(void *ctx, uint64_t next) {
        auto *r = static_cast<mock_rip *>(ctx);
        if (r->fail)
            return false;
        r->rip = next;
        return true;
    }

    void test_vclock() {
        mock_clock mc{};
        syle::vclock clk(sample_mock, &mc, true);
        uint64_t t = 999;
        assert(!clk.now_ns(t) && t == 999);
        assert(clk.start() && clk.started() && !clk.paused());

        mc.ns = 1500;
        assert(clk.now_ns(t) && t == 500);

        // Pause at 1500, advance host to 4500 -> frozen at 500
        assert(clk.pause() && clk.paused());
        mc.ns = 4500;
        assert(clk.now_ns(t) && t == 500);

        // Resume at 4500, advance to 5000 -> virtual time = 1000
        assert(clk.resume() && !clk.paused());
        mc.ns = 5000;
        assert(clk.now_ns(t) && t == 1000);

        // Epoch drift rejected without clobbering output
        mc.epoch = 2;
        t = 777;
        assert(!clk.now_ns(t) && t == 777);
        assert(!clk.pause() && clk.failed());
    }

    void test_clock_regression() {
        mock_clock m{};
        syle::vclock clock(sample_mock, &m);
        uint64_t value = 0;
        assert(clock.start());
        m.ns = 2000;
        assert(clock.now_ns(value) && value == 1000);
        m.ns = 1500;
        assert(!clock.now_ns(value) && value == 1000 && clock.failed());
        m.ns = 3000;
        assert(!clock.now_ns(value));
    }

    void test_device_reentry() {
        using namespace syle::vm_devices;
        lpit2 pit{};
        assert(lpit2_init(&pit, 100));
        vdev dev;
        assert(dev.bind({&pit, nullptr, nullptr, nullptr}, {}));
        uint64_t rax = 0xb0;
        auto callback = [](void *ctx, uint64_t) {
            auto &d = *static_cast<vdev *>(ctx);
            assert(!d.poll(100) && d.failed());
            return true;
        };
        const auto before = pit;
        assert(dev.handle_pio({0x1000, 0x430000, 1, 0, 30}, rax, 0x43, 100, 0x202, &dev, callback) ==
               io_tx_status::fatal);
        assert(dev.failed() && pit.failed && rax == 0xb0);
        // Reentry must not commit the mode-0 command.
        pit.failed = before.failed;
        assert(std::memcmp(&pit, &before, sizeof pit) == 0);
    }

    void test_shared_pit_port() {
        using namespace syle::vm_devices;
        lpit2 pit{};
        lpd_domain isa{};
        assert(lpit2_init(&pit, 0) && lpd_init_sources(&isa, 1, 49));
        vdev dev;
        assert(dev.bind({&pit, nullptr, nullptr, &isa}, {}));
        const auto before = pit;
        uint64_t rax = 0x34;
        mock_rip rip{};
        assert(dev.handle_pio({0x1000, 0x430000, 1, 0, 30}, rax, 0x43, 0, 0x202, &rip, commit_rip) ==
               io_tx_status::committed);
        assert(std::memcmp(&pit, &before, sizeof pit) == 0 && lpd_valid(&isa));
        isa.failed = true;
        assert(dev.failed() && !dev.poll(1));
    }

    void test_vdev() {
        lpit2 pit{};
        assert(lpit2_init(&pit, 100));
        linux_uart uart{};
        linux_uart_init(&uart);

        mock_sink sink_state{};
        syle::vm_devices::vdev dev;
        syle::vm_devices::device_bindings b{};
        b.pit2 = &pit;
        b.uart = &uart;
        syle::vm_devices::irq_sink sink{&sink_state, on_irq, nullptr, nullptr};
        assert(dev.bind(b, sink));

        // 1. PIT2 mode-0 command write on port 0x43
        mock_rip mr{};
        uint64_t rax = 0xb0, rdx = 0x43;
        syle::vm_devices::pio_exit ex{0x1000, (0x43ULL << 16), 1, 0, 30};
        auto st = dev.handle_pio(ex, rax, rdx, 100, 0x202, &mr, commit_rip);
        assert(st == syle::vm_devices::io_tx_status::committed && mr.rip == 0x1001 && !dev.failed());

        // 2. UART LCR write (8N1) on port 0x3FB -> triggers irq_sink(gsi=4)
        rax = 0x03;
        rdx = 0x3fb;
        ex = {0x1001, (0x3fbULL << 16), 1, 0, 30};
        st = dev.handle_pio(ex, rax, rdx, 150, 0x202, &mr, commit_rip);
        assert(st == syle::vm_devices::io_tx_status::committed && mr.rip == 0x1002);
        assert(sink_state.irq_calls == 1 && sink_state.last_gsi == 4);

        // 3. Unmapped port -> rejected, no RIP change, not failed
        rax = 0;
        rdx = 0x2f8;
        ex = {0x1002, (0x2f8ULL << 16) | 8, 1, 0, 30};
        st = dev.handle_pio(ex, rax, rdx, 160, 0x202, &mr, commit_rip);
        assert(st == syle::vm_devices::io_tx_status::rejected && mr.rip == 0x1002 && !dev.failed());

        // 4. Poll advances PIT2 cleanly
        assert(dev.poll(200));

        // 5. Failed RIP commit -> fatal and sticky failed
        mr.fail = true;
        rax = 0x03;
        rdx = 0x3fb;
        ex = {0x1002, (0x3fbULL << 16), 1, 0, 30};
        st = dev.handle_pio(ex, rax, rdx, 250, 0x202, &mr, commit_rip);
        assert(st == syle::vm_devices::io_tx_status::fatal && dev.failed());
        assert(!dev.quiesce());
    }

    void test_vdev_extended_bus() {
        syle::vm_devices::vdev dev;
        auto &st = dev.state();
        struct counts {
                unsigned post{}, rtc{}, fwcfg{}, ps2{}, pci{}, console{}, ioapic{}, disk{}, polls{};
        } c{};
        static counts *g_c = nullptr;
        g_c = &c;

        syle::vm_devices::device_bindings b{};
        b.post = &st.post;
        b.rtc = &st.rtc;
        b.rtc_guard = &st.rtc_access;
        b.fwcfg = &st.firmware_config;
        b.ps2 = &st.ps2;
        b.pci = &st.pci;
        b.console = &st.console;
        b.ioapic = &st.ioapic;
        b.disk_readonly = &st.disk_readonly;
        b.disk_writable = &st.disk_writable;
        b.disk_access = &st.disk_access;
        b.block_work = &st.block_work;

        b.ext.handle_post = [](lp80_state *, const syle::vm_devices::pio_exit &ex, uint64_t &, void *ctx,
                               bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->post;
            return commit(ctx, ex.rip + ex.len);
        };
        b.ext.handle_rtc = [](fcr_state *, fcr_access_guard *, const syle::vm_devices::pio_exit &ex, uint64_t &,
                              uint64_t, void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->rtc;
            return commit(ctx, ex.rip + ex.len);
        };
        b.ext.handle_fwcfg = [](fwc_state *, const syle::vm_devices::pio_scalar_decoded &, uint64_t &, uint64_t rip,
                                unsigned len, void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->fwcfg;
            return commit(ctx, rip + len);
        };
        b.ext.handle_ps2 = [](ps2_controller_state *, const syle::vm_devices::pio_exit &ex, uint64_t &, uint64_t,
                              void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->ps2;
            return commit(ctx, ex.rip + ex.len);
        };
        b.ext.poll_ps2 = [](ps2_controller_state *, uint64_t, const syle::vm_devices::irq_sink &) noexcept {
            ++g_c->polls;
            return true;
        };
        b.ext.handle_pci = [](fpp_state *, const syle::vm_devices::pio_scalar_decoded &, uint64_t &, uint64_t rip,
                              unsigned len, uint64_t, void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->pci;
            return commit(ctx, rip + len);
        };
        b.ext.poll_pci = [](fpp_state *, const syle::vm_devices::irq_sink &) noexcept {
            ++g_c->polls;
            return true;
        };
        b.ext.claims_console_pio = [](const fcon_state *, uint16_t port) noexcept { return port == 0x2f8u; };
        b.ext.handle_console = [](fcon_state *, const syle::vm_devices::pio_scalar_decoded &, uint64_t &, uint64_t rip,
                                  unsigned len, void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->console;
            return commit(ctx, rip + len);
        };
        b.ext.poll_console = [](fcon_state *) noexcept {
            ++g_c->polls;
            return true;
        };
        b.ext.handle_ioapic = [](routed_ioapic_state *, uint64_t off, unsigned w, bool, uint64_t &val, void *ctx,
                                 bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->ioapic;
            if (off == 0x10u && w == 4u)
                val = 0x1234u;
            return commit(ctx, val);
        };
        b.ext.claims_disk_pio = [](uint16_t port) noexcept { return port == 0xc000u; };
        b.ext.handle_disk_pio = [](vrt *, vrwt *, firmware_block_access *, firmware_block_work *,
                                   const syle::vm_devices::pio_scalar_decoded &, uint64_t &, uint64_t rip, unsigned len,
                                   void *ctx, bool (*commit)(void *, uint64_t)) noexcept {
            ++g_c->disk;
            return commit(ctx, rip + len);
        };
        b.ext.poll_disk = [](firmware_block_work *) noexcept {
            ++g_c->polls;
            return true;
        };

        assert(dev.bind(b, {}));
        syle::bus bus;
        syle::vm_detail::bus_binding storage{};
        dev.attach_bus(bus, storage, nullptr, 10000);

        uint64_t val = 0x55;
        assert(bus.pio(0x80, 1, true, val) && c.post == 1);
        assert(bus.pio(0x70, 1, true, val) && c.rtc == 1);
        assert(bus.pio(0x510, 2, true, val) && c.fwcfg == 1);
        assert(bus.pio(0x64, 1, false, val) && c.ps2 == 1);
        assert(bus.pio(0xcf8, 4, true, val) && c.pci == 1);
        assert(bus.pio(0x2f8, 1, true, val) && c.console == 1);
        assert(bus.pio(0xc000, 2, true, val) && c.disk == 1);
        assert(bus.mmio(0xfec00010, 4, false, val) && c.ioapic == 1 && val == 0x1234u);
        bus.tick(30000);
        assert(c.polls == 4);
        assert(storage.vdev_ctx.now_ns == 30000);

        // Verify default production handlers (no extended_ops) work on real vm_device_state
        syle::vm_devices::vdev prod;
        auto &pst = prod.state();
        syle::vm_devices::device_bindings pb{};
        pb.post = &pst.post;
        pb.rtc = &pst.rtc;
        pb.rtc_guard = &pst.rtc_access;
        pb.fwcfg = &pst.firmware_config;
        pb.ps2 = &pst.ps2;
        pb.pci = &pst.pci;
        pb.console = &pst.console;
        pb.ioapic = &pst.ioapic;
        assert(prod.bind(pb, {}));
        syle::bus prod_bus;
        syle::vm_detail::bus_binding prod_storage{};
        prod.attach_bus(prod_bus, prod_storage, nullptr, 1000);
        uint64_t pval = 0x42;
        assert(prod_bus.pio(0x80, 1, true, pval) && pst.post.last == 0x42 && pst.post.writes == 1);
        prod_bus.tick(50000);
        assert(prod_storage.vdev_ctx.now_ns == 50000);
        assert(prod_bus.pio(0x64, 1, false, pval) && pst.ps2.last_poll == (50000ULL * 1193182ULL) / 1000000000ULL);
        pval = 0x10;
        assert(prod_bus.mmio(0xfec00000, 4, true, pval) && pst.ioapic.io.selector == 0x10);
        pval = 0x00000033;
        assert(prod_bus.mmio(0xfec00010, 4, true, pval) && pst.ioapic.io.pins[0].low == 0x33);
        // Verify PM timer runs at 3,579,545 Hz (independent of PIT 1,193,182 Hz)
        prod_bus.tick(1000000000ULL);
        assert(prod_bus.pio(0xb008, 4, false, pval) && pval == 3579545ULL);

        // Verify disk initialization PIO (status write before started==true) is claimed & committed
        static uint8_t dummy_disk[512]{};
        vrt ro_disk{};
        vro_io ro_io{};
        ro_io.admit = [](void *, uint64_t, size_t, bool) -> bool { return true; };
        ro_io.read = [](void *, uint64_t, void *, size_t) -> bool { return true; };
        ro_io.write = [](void *, uint64_t, const void *, size_t) -> bool { return true; };
        ro_io.release = [](void *) -> void {};
        assert(vrt_init(&ro_disk, ro_io, dummy_disk, sizeof(dummy_disk)));
        ro_disk.bar = 0xc040u;
        ro_disk.command = 0x01u;
        assert(!ro_disk.started && !ro_disk.probe);
        pb.disk_readonly = &ro_disk;
        assert(prod.bind(pb, {}));
        pval = 1u;
        assert(prod_bus.pio(0xc040u + 18u, 1, true, pval) && ro_disk.status == 1u);

        prod_storage.unbind(prod_bus);
        assert(!prod_bus.pio(0x80, 1, true, pval));
    }
}  // namespace

int main() {
    test_vclock();
    test_clock_regression();
    test_device_reentry();
    test_shared_pit_port();
    test_vdev();
    test_vdev_extended_bus();
    std::puts("vclock/vdev: monotonic pause-freeze, PIO routing, irq_sink and sticky failure PASS");
    return 0;
}
