#include <cassert>
#include <cstdio>
#include <cstring>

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
}  // namespace

int main() {
    test_vclock();
    test_clock_regression();
    test_device_reentry();
    test_shared_pit_port();
    test_vdev();
    std::puts("vclock/vdev: monotonic pause-freeze, PIO routing, irq_sink and sticky failure PASS");
    return 0;
}
