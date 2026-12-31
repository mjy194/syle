#include <cassert>
#include <cstdint>
#include <cstdio>

#include "../vm/bus.hpp"
#include "../vm/devices/pc_firmware.hpp"
#include "../vm/devices/uart/runtime.h"
#include "../vm/irq/vlapic.hpp"

namespace {

    struct uart_irq_mock {
            bool fail_sync{};
            unsigned sync_calls{};
            bool last_level{};
    };

    bool mock_uart_sync_irq(void *raw, unsigned irq, bool level) noexcept {
        auto &m = *static_cast<uart_irq_mock *>(raw);
        ++m.sync_calls;
        if (irq != 4u)
            return false;
        m.last_level = level;
        return !m.fail_sync;
    }

    struct uart_bus_ctx {
            linux_uart live{};
            linux_uart staged{};
            bool stage_active{};
            uint64_t next_tx_id{1u};
            uint64_t active_tx_id{};
    };

    syle::io_status uart_pio_stage(void *raw, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                   uint64_t &out_tx_id) noexcept {
        auto &ctx = *static_cast<uart_bus_ctx *>(raw);
        if (width != 1u || ctx.stage_active || port < 0x3f8u || port > 0x3ffu)
            return syle::io_status::rejected;
        ctx.staged = ctx.live;
        uint8_t byte = write ? static_cast<uint8_t>(val & 0xffu) : 0u;
        if (!linux_uart_access(&ctx.staged, static_cast<unsigned>(port - 0x3f8u), write, &byte))
            return syle::io_status::rejected;
        if (!write)
            val = byte;
        ctx.stage_active = true;
        ctx.active_tx_id = ctx.next_tx_id++;
        out_tx_id = ctx.active_tx_id;
        return syle::io_status::ok;
    }

    void uart_pio_commit(void *raw, uint64_t tx_id, bool publish) noexcept {
        auto &ctx = *static_cast<uart_bus_ctx *>(raw);
        if (!ctx.stage_active || tx_id != ctx.active_tx_id)
            return;
        if (publish)
            ctx.live = ctx.staged;
        ctx.stage_active = false;
        ctx.active_tx_id = 0u;
    }

    constexpr syle::dev_ops kUartStagedOps{
        .pio_stage = uart_pio_stage,
        .pio_commit = uart_pio_commit,
    };

    void test_uart_staged_publish_and_rollback() {
        syle::bus b{};
        uart_bus_ctx ctx{};
        linux_uart_init(&ctx.live);
        assert(b.register_pio(0x3f8u, 8u, &ctx, &kUartStagedOps));

        // 1. Staged write rolled back (publish=false) leaves live state untouched.
        syle::bus::staged_pio tx{};
        bool used = false;
        uint64_t val = 0x03u;
        assert(b.pio_stage(0x3fbu, 1u, true, val, tx, used) == syle::io_status::ok && used);
        b.pio_finish(tx, false);
        assert(ctx.live.lcr == 0u);

        // 2. Staged write published (publish=true) updates live LCR and TX byte.
        val = 0x03u;
        assert(b.pio_stage(0x3fbu, 1u, true, val, tx, used) == syle::io_status::ok && used);
        b.pio_finish(tx, true);
        assert(ctx.live.lcr == 0x03u);

        val = 'A';
        assert(b.pio_stage(0x3f8u, 1u, true, val, tx, used) == syle::io_status::ok && used);
        b.pio_finish(tx, true);
        uint8_t out_ch = 0u;
        assert(linux_uart_drain(&ctx.live, &out_ch) && out_ch == 'A');

        // 3. Invalid width is cleanly rejected without opening a transaction.
        val = 0u;
        assert(b.pio_stage(0x3f8u, 2u, false, val, tx, used) == syle::io_status::rejected);
        assert(!ctx.stage_active);
        assert(b.try_close_all());
    }

    void test_pc_firmware_reset_port() {
        syle::bus b{};
        syle::vm_devices::pc_firmware firmware{};
        firmware.init({});
        assert(firmware.register_on(b));

        uint64_t elcr = 0xff;
        assert(b.pio_tx(0x4d0, 1, true, elcr) == syle::io_status::ok);
        assert(b.pio_tx(0x4d1, 1, true, elcr) == syle::io_status::ok);
        assert(b.pio_tx(0x4d0, 2, true, elcr) == syle::io_status::rejected);
        assert(b.pio_tx(0x4d0, 1, false, elcr) == syle::io_status::ok && elcr == 0xf8);
        assert(b.pio_tx(0x4d1, 1, false, elcr) == syle::io_status::ok && elcr == 0xde);
        uint64_t value = 0x02u;
        assert(firmware.handle_reset_port(1u, true, value) == syle::io_status::ok);
        assert(!firmware.poweroff_requested());

        value = 0x06u;
        assert(firmware.handle_reset_port(1u, true, value) == syle::io_status::rejected);
        assert(!firmware.poweroff_requested());

        firmware.unregister_from(b);
        value = 0u;
        assert(b.pio_tx(0x4d0, 1, false, elcr) == syle::io_status::rejected);
        assert(b.pio_tx(0xcf9u, 1u, true, value) == syle::io_status::rejected);
    }

    struct hpet_irq_ctx {
        uint64_t now_ns{};
        unsigned deliveries{};
        uint32_t pin{};
        uint32_t dest{};
        bool logical{};
        uint8_t vec{};
        bool level{};
    };

    uint64_t hpet_now(void *raw) noexcept {
        return static_cast<hpet_irq_ctx *>(raw)->now_ns;
    }

    void hpet_deliver(void *raw, uint32_t pin, uint32_t dest, bool logical, uint8_t vec, bool level) noexcept {
        auto &ctx = *static_cast<hpet_irq_ctx *>(raw);
        ++ctx.deliveries;
        ctx.pin = pin;
        ctx.dest = dest;
        ctx.logical = logical;
        ctx.vec = vec;
        ctx.level = level;
    }

    void test_cascaded_pic() {
        syle::bus bus{};
        syle::vm_devices::pc_firmware fw{};
        hpet_irq_ctx irq{};
        fw.init({.clock_ctx = &irq, .now_ns = hpet_now, .irq_ctx = &irq, .ioapic_deliver = hpet_deliver});
        assert(fw.register_on(bus));
        auto write = [&](uint16_t port, uint64_t value) {
            assert(bus.pio_tx(port, 1, true, value) == syle::io_status::ok);
        };
        auto read = [&](uint16_t command, bool isr = false) {
            write(command, isr ? 0x0b : 0x0a);
            uint64_t value{};
            assert(bus.pio_tx(command, 1, false, value) == syle::io_status::ok);
            return value;
        };
        auto init = [&](uint8_t icw4) {
            write(0x20, 0x11); write(0xa0, 0x11);
            write(0x21, 0x20); write(0xa1, 0x28);
            write(0x21, 4); write(0xa1, 2);
            write(0x21, icw4); write(0xa1, icw4);
            write(0x21, 0xff); write(0xa1, 0xff);
        };
        auto expect = [&](uint8_t vector) {
            uint8_t actual = 0xff;
            assert(fw.has_pending_irq() == (vector != 0));
            assert(fw.pop_irq(actual) == (vector != 0));
            assert(actual == (vector ? vector : 0xff));
        };
        auto pulse = [&](uint8_t line) {
            fw.set_irq_level(line, true);
            fw.set_irq_level(line, false);
        };
        init(1);
        // A short masked edge survives deassertion. A held edge cannot repeat
        // on EOI, but a second rising edge during service must survive it.
        pulse(4);
        assert(read(0x20) == 0x10);
        expect(0);
        write(0x21, 0);
        expect(0x24);
        assert(!read(0x20) && read(0x20, true) == 0x10);
        fw.set_irq_level(4, true);
        expect(0);
        write(0x20, 0x64);
        expect(0x24);
        write(0x20, 0x20);
        fw.set_irq_level(4, true);
        expect(0);
        write(0x4d0, 0x10);
        expect(0x24);
        assert(read(0x20) == 0x10);
        expect(0);
        write(0x20, 0x20);
        expect(0x24);
        fw.set_irq_level(4, false);
        write(0x20, 0x20);
        pulse(4);
        expect(0);
        assert(fw.take_eoi_count() == 4);

        // The slave's IMR gates the cascade signal, while masking IRQ2 on
        // the master gates delivery only. Both chips enter service together.
        pulse(11);
        assert(read(0xa0) == 8 && !read(0x20));
        write(0x21, 4);
        write(0xa1, 0);
        assert(read(0x20) == 4);
        expect(0);
        write(0x21, 0);
        expect(0x2b);
        assert(read(0x20, true) == 4 && read(0xa0, true) == 8);
        assert(!read(0x20) && !read(0xa0));
        pulse(5);
        expect(0); // Lower master priority than the cascade.
        pulse(1);
        expect(0x21);
        write(0x20, 0x20);
        assert(read(0x20, true) == 4);
        write(0xa0, 0x63);
        expect(0);
        write(0x20, 0x62);
        expect(0x25);
        write(0x20, 0x20);
        assert(fw.take_eoi_count() == 3);

        write(0x4d1, 8);
        fw.set_irq_level(11, true);
        expect(0x2b);
        assert(read(0xa0) == 8 && !read(0x20));
        write(0xa0, 0x20);
        assert(read(0x20) == 4);
        expect(0);
        write(0x20, 0x20);
        expect(0x2b);
        write(0x20, 0x20);
        expect(0);
        fw.set_irq_level(11, false);
        write(0xa0, 0x20);
        expect(0);
        assert(fw.take_eoi_count() == 2);

        init(3); // AEOI on both chips.
        write(0x21, 0); write(0xa1, 0);
        fw.set_irq_level(11, true);
        expect(0x2b);
        assert(!read(0x20, true) && !read(0xa0, true));
        expect(0x2b);
        write(0x4d1, 0);
        expect(0);
        fw.set_irq_level(11, false);
        pulse(11);
        expect(0x2b);
        expect(0);

        // PIT IRQ0 also pulses IOAPIC GSI 2, never PIC IRQ2.
        uint64_t value = 0x14;
        assert(bus.mmio_tx(0xfec00000, 4, true, value) == syle::io_status::ok);
        value = 0x41;
        assert(bus.mmio_tx(0xfec00010, 4, true, value) == syle::io_status::ok);
        write(0x43, 0x14); write(0x40, 100);
        irq.now_ns = 100000;
        fw.poll_pit0();
        assert(irq.deliveries == 1 && irq.pin == 2 && irq.vec == 0x41 && !irq.level);
        assert(read(0x20) == 1 && !read(0xa0));
        expect(0x20);
        expect(0);
        fw.unregister_from(bus);

        // A non-default ACPI override must not latch another ISA edge even
        // when the chosen GSI numerically matches a slave IRQ.
        fw.reset();
        irq = {};
        syle::vm_devices::plat_conf platform{};
        platform.pit_gsi = 11;
        fw.init({.platform = platform, .clock_ctx = &irq, .now_ns = hpet_now,
                 .irq_ctx = &irq, .ioapic_deliver = hpet_deliver});
        assert(fw.register_on(bus));
        init(1);
        write(0x21, 0); write(0xa1, 0);
        value = 0x26;
        assert(bus.mmio_tx(0xfec00000, 4, true, value) == syle::io_status::ok);
        value = 0x42;
        assert(bus.mmio_tx(0xfec00010, 4, true, value) == syle::io_status::ok);
        write(0x43, 0x14); write(0x40, 100);
        irq.now_ns = 100000;
        fw.poll_pit0();
        assert(irq.deliveries == 1 && irq.pin == 11 && irq.vec == 0x42);
        expect(0x20);
        write(0x20, 0x20);
        expect(0);
        assert(!read(0xa0));
        fw.unregister_from(bus);
    }

    void test_pic_lapic_aeoi() {
        syle::bus bus{};
        syle::vm_devices::pc_firmware fw{};
        fw.init({});
        assert(fw.register_on(bus));
        syle::vlapic lapic;
        lapic.reset();
        auto write = [&](uint16_t port, uint64_t value) {
            assert(bus.pio_tx(port, 1, true, value) == syle::io_status::ok);
        };
        auto init = [&](bool master_auto, bool slave_auto) {
            write(0x20, 0x11); write(0xa0, 0x11);
            write(0x21, 0x20); write(0xa1, 0x28);
            write(0x21, 4); write(0xa1, 2);
            write(0x21, master_auto ? 3 : 1); write(0xa1, slave_auto ? 3 : 1);
            write(0x21, 0); write(0xa1, 0);
        };
        auto pulse = [&](uint8_t irq) {
            fw.set_irq_level(irq, true);
            fw.set_irq_level(irq, false);
        };
        uint8_t vec{};
        auto queue = [&](uint8_t irq) {
            pulse(irq);
            assert(fw.pop_irq(vec, &lapic) && vec == 0x20 + irq);
        };
        auto accept = [&](uint8_t expected) {
            assert(lapic.peek_irq(vec) && vec == expected);
            assert(lapic.pop_irq(vec) && vec == expected);
        };
        init(true, true);
        for (unsigned i = 0; i < 2; ++i) {
            queue(11);
            accept(0x2b);
            assert(!lapic.ppr() && !fw.take_eoi_count() && !lapic.last_eoi_valid());
        }

        // A rejected handoff preserves the PIC edge. A blocked LAPIC request
        // remains visible in IRR until acceptance, including across PIC ICWs.
        lapic.reset(0, false);
        pulse(4);
        assert(!fw.pop_irq(vec, &lapic) && fw.has_pending_irq());
        lapic.reset();
        lapic.set_tpr(0x30);
        assert(fw.pop_irq(vec, &lapic) && vec == 0x24 && !fw.has_pending_irq());
        assert(!lapic.pop_irq(vec) && lapic.tpr_threshold() == 2);
        uint64_t bits{};
        assert(lapic.rd(lapic.reg_irr_base + 0x10, bits) && bits == (1u << 4));
        init(false, false);
        lapic.set_tpr(0);
        accept(0x24);
        assert(!lapic.ppr() && !lapic.peek_irq(vec));

        // AEOI cannot retire a higher-priority in-service level interrupt.
        init(true, false);
        assert(lapic.inject(0x51, lapic.mode_fixed_level));
        accept(0x51);
        queue(11);
        write(0xa0, 0x20);
        assert(!fw.take_eoi_count() && !lapic.pop_irq(vec) && lapic.ppr() == 0x50);
        bool level{};
        assert(lapic.eoi_vec(vec, level) && vec == 0x51 && level);
        accept(0x2b);
        assert(!lapic.ppr() && lapic.last_eoi_vec() == 0x51);

        // The master determines the bridge contract in both mixed modes.
        init(false, true);
        queue(11);
        accept(0x2b);
        assert(lapic.ppr() == 0x20);
        write(0x20, 0x20);
        assert(fw.take_eoi_count() == 1);
        lapic.eoi();
        assert(!lapic.ppr());

        // A normal request at the same vector retains its TMR and EOI.
        init(true, true);
        queue(11);
        assert(lapic.inject(0x2b, lapic.mode_fixed_level));
        accept(0x2b);
        assert(!lapic.peek_irq(vec) && lapic.eoi_vec(vec, level) && vec == 0x2b && level);
        accept(0x2b);
        assert(!lapic.ppr() && !lapic.peek_irq(vec));
        queue(11);
        lapic.reset();
        assert(!lapic.peek_irq(vec));
        fw.unregister_from(bus);
    }

    void test_hpet_interrupt_status_is_w1c_and_latched() {
        syle::bus b{};
        syle::vm_devices::pc_firmware firmware{};
        hpet_irq_ctx irq{};
        constexpr uint64_t ioapic_base = UINT64_C(0xfec10000);
        constexpr uint64_t hpet_base = UINT64_C(0xfed10000);
        syle::vm_devices::plat_conf platform{};
        platform.ioapic_base = ioapic_base;
        platform.hpet_base = hpet_base;
        platform.ioapic_id = 2u;
        platform.hpet_period_fs = UINT64_C(50000000);
        platform.hpet_capabilities = UINT64_C(0x80860202);
        firmware.init({.platform = platform, .vcpu_count = 1u, .clock_ctx = &irq, .now_ns = hpet_now,
                       .irq_ctx = &irq, .ioapic_deliver = hpet_deliver});
        assert(firmware.register_on(b));

        uint64_t value = 0u;
        assert(b.mmio_tx(ioapic_base + 0x10u, 4u, false, value) == syle::io_status::ok);
        assert(value == UINT64_C(0x02000000));

        value = 0x16u;
        assert(b.mmio_tx(ioapic_base, 4u, true, value) == syle::io_status::ok);
        value = 0x40u;
        assert(b.mmio_tx(ioapic_base + 0x10u, 4u, true, value) == syle::io_status::ok);
        value = 0x17u;
        assert(b.mmio_tx(ioapic_base, 4u, true, value) == syle::io_status::ok);
        value = 0u;
        assert(b.mmio_tx(ioapic_base + 0x10u, 4u, true, value) == syle::io_status::ok);

        value = 0u;
        assert(b.mmio_tx(hpet_base, 4u, false, value) == syle::io_status::ok);
        assert(value == platform.hpet_capabilities);
        assert(b.mmio_tx(hpet_base, 8u, false, value) == syle::io_status::ok);
        assert(value == ((platform.hpet_period_fs << 32u) | platform.hpet_capabilities));
        value = 1u;
        assert(b.mmio_tx(hpet_base + 0x10u, 4u, true, value) == syle::io_status::ok);
        value = 6u; /* INT_ENB_CNF | level-triggered (W1C status latches in level mode per HPET 2.3.5) */
        assert(b.mmio_tx(hpet_base + 0x100u, 4u, true, value) == syle::io_status::ok);
        value = 1000u;
        assert(b.mmio_tx(hpet_base + 0x108u, 4u, true, value) == syle::io_status::ok);

        irq.now_ns = 100000u;
        firmware.poll_hpet();
        assert(irq.deliveries == 1u && irq.pin == 3u && irq.vec == 0x40u && !irq.logical);
        assert(firmware.hpet_expirations() == 1u && firmware.hpet_status_clears() == 0u);
        value = 0u;
        assert(b.mmio_tx(hpet_base + 0x20u, 8u, false, value) == syle::io_status::ok && value == 1u);
        assert(firmware.hpet_status_reads() == 1u && firmware.hpet_status_writes() == 0u);

        firmware.poll_hpet();
        assert(irq.deliveries == 1u);
        value = 1u;
        assert(b.mmio_tx(hpet_base + 0x20u, 8u, true, value) == syle::io_status::ok);
        assert(firmware.hpet_status_clears() == 1u && firmware.hpet_status_writes() == 1u);
        value = 0u;
        assert(b.mmio_tx(hpet_base + 0x20u, 8u, false, value) == syle::io_status::ok && value == 0u);
        firmware.unregister_from(b);
    }

    void test_invalid_platform_irq_routes_are_rejected() {
        syle::bus b{};
        syle::vm_devices::pc_firmware firmware{};
        syle::vm_devices::plat_conf platform{};
        platform.hpet_timer0_irq = 32u;
        firmware.init({.platform = platform});
        assert(!firmware.register_on(b));

        platform.hpet_timer0_irq = static_cast<uint8_t>(platform.ioapic_pin_count);
        firmware.init({.platform = platform});
        assert(!firmware.register_on(b));

        platform = {};
        platform.pm1a_evt_blk = 0x10000u;
        assert(!platform.valid());
        firmware.init({.platform = platform});
        assert(!firmware.register_on(b));

        platform = {};
        platform.pm1a_evt_blk = 0xfffeu; // Start is in range, but the four-byte block wraps.
        assert(!platform.valid());

        platform = {};
        platform.pm1a_cnt_blk = 0xffffu; // Two-byte block wraps.
        assert(!platform.valid());

        platform = {};
        platform.pm_tmr_blk = 0xffffu; // Four-byte block wraps.
        assert(!platform.valid());

        platform = {};
        platform.sci_irq = 256u;
        assert(!platform.valid());

        platform = {};
        platform.sci_irq = static_cast<uint16_t>(platform.ioapic_pin_count);
        assert(!platform.valid());

        platform = {};
        platform.pit_gsi = static_cast<uint8_t>(platform.ioapic_pin_count);
        assert(!platform.valid());

        platform = {};
        platform.ioapic_base = UINT64_MAX - 0xfffu;
        assert(!platform.valid());
        platform = {};
        platform.ioapic_base += 1u;
        assert(!platform.valid());
        platform = {};
        platform.ioapic_base = UINT64_C(0x100000000);
        assert(!platform.valid());
        platform = {};
        platform.hpet_base = platform.ioapic_base;
        assert(!platform.valid());
        platform = {};
        platform.lapic_base = platform.ioapic_base;
        assert(!platform.valid());
        platform = {};
        platform.lapic_base = platform.hpet_base;
        assert(!platform.valid());

        platform = {};
        platform.pm1a_evt_blk = 0x20u;
        assert(!platform.valid()); // Conflicts with the master PIC.
        platform = {};
        platform.pm1a_evt_blk = platform.pm1a_cnt_blk;
        assert(!platform.valid()); // PM blocks overlap each other.
    }

    void test_firmware_rejects_duplicate_registration_and_init() {
        syle::bus b{};
        syle::vm_devices::pc_firmware firmware{};
        firmware.init({});
        assert(firmware.register_on(b));
        assert(!firmware.register_on(b));

        syle::vm_devices::pc_firmware::config changed{};
        changed.platform.ioapic_base = UINT64_C(0xfec10000);
        firmware.init(changed); // Must not replace the active registration's platform.
        firmware.unregister_from(b);

        uint64_t value = 0u;
        assert(b.mmio_tx(UINT64_C(0xfec00000), 4u, false, value) == syle::io_status::rejected);
        assert(b.mmio_tx(UINT64_C(0xfec10000), 4u, false, value) == syle::io_status::rejected);
    }

    void test_unregister_failure_retains_registration_state() {
        syle::bus owner{};
        syle::bus other{};
        syle::vm_devices::pc_firmware firmware{};
        firmware.init({});
        assert(firmware.register_on(owner));

        firmware.unregister_from(other); // Wrong bus cannot retire owner registrations.
        assert(!firmware.register_on(other));
        uint64_t value = 0u;
        assert(owner.mmio_tx(UINT64_C(0xfec00000), 4u, false, value) == syle::io_status::ok);

        firmware.unregister_from(owner);
        assert(owner.mmio_tx(UINT64_C(0xfec00000), 4u, false, value) == syle::io_status::rejected);
        assert(firmware.register_on(other));
        firmware.unregister_from(other);
    }

    void test_uart_runtime_irq_retry_contract() {
        uart_irq_mock irq_mock{};
        linux_uart_runtime rt{};
        assert(lurt_init(&rt, &irq_mock, mock_uart_sync_irq));

        uint8_t mcr = 0x08u;
        assert(linux_uart_access(&rt.uart, 4u, true, &mcr));
        uint8_t ier = 0x01u;
        assert(linux_uart_access(&rt.uart, 1u, true, &ier));

        irq_mock.fail_sync = true;
        bool accepted = false;
        assert(lurt_receive(&rt, 'Z', &accepted) == LURT_IRQ_PENDING);
        assert(accepted);
        assert(rt.irq_dirty);

        irq_mock.fail_sync = false;
        assert(lurt_retry_irq(&rt) == LURT_COMMITTED);
        assert(!rt.irq_dirty);
        assert(irq_mock.last_level);

        uint8_t rbr = 0u;
        assert(linux_uart_access(&rt.uart, 0u, false, &rbr));
        assert(rbr == 'Z');
    }

    void test_vlapic_tpr_threshold_and_logical_ppr_routing() {
        syle::vlapic apics[4]{};
        for (uint32_t i = 0u; i < 4u; ++i)
            apics[i].reset(i, true);

        // 1. TPR threshold behavior across TPR, pending IRR, and ISR states.
        assert(apics[0].tpr_threshold() == 0u);
        assert(apics[0].inject(0xd1u, syle::vlapic::mode_fixed_edge));
        // TPR=0, pending 0xD1 -> deliverable immediately, threshold=0.
        assert(apics[0].tpr() == 0u);
        assert(apics[0].tpr_threshold() == 0u);
        // TPR=0xD0 masks 0xD1 (class 0xD <= 0xD) -> threshold=0xD so lowering CR8 below 0xD exits.
        apics[0].set_tpr(0xd0u);
        assert(apics[0].tpr_threshold() == 0xdu);
        // TPR=0xE0 also masks 0xD1 -> threshold=0xD.
        apics[0].set_tpr(0xe0u);
        assert(apics[0].tpr_threshold() == 0xdu);
        // Pop higher-priority 0xE1 into ISR: now ISR class 0xE masks 0xD1 regardless of TPR -> threshold=0.
        assert(apics[0].inject(0xe1u, syle::vlapic::mode_fixed_edge));
        apics[0].set_tpr(0x00u);
        uint8_t vec = 0u;
        assert(apics[0].pop_irq(vec) && vec == 0xe1u);
        apics[0].set_tpr(0xd0u);
        assert(apics[0].tpr_threshold() == 0u);
        // EOI clears 0xE1 from ISR -> 0xD1 is again only masked by TPR=0xD0 -> threshold=0xD.
        apics[0].eoi();
        assert(apics[0].tpr_threshold() == 0xdu);
        // Lower TPR to 0xC0 -> 0xD1 deliverable -> threshold=0.
        apics[0].set_tpr(0xc0u);
        assert(apics[0].tpr_threshold() == 0u);
        assert(apics[0].pop_irq(vec) && vec == 0xd1u);
        apics[0].eoi();
        apics[0].set_tpr(0u);

        // 2. Logical destination (DFR/LDR) and lowest-priority PPR selection across 4 LAPICs.
        auto matches = [](const syle::vlapic &a, uint32_t dest8) noexcept -> bool {
            const uint32_t ldr = (a.ldr() >> 24) & 0xffu;
            const uint32_t dfr_model = (a.dfr() >> 28) & 0xfu;
            if (dfr_model == 0xfu)
                return (ldr & dest8) != 0u;
            if (dfr_model == 0x0u)
                return ((ldr >> 4) == (dest8 >> 4)) && (((ldr & 0xfu) & (dest8 & 0xfu)) != 0u);
            return false;
        };
        // LDR=0 must never match any logical destination.
        for (uint32_t i = 0u; i < 4u; ++i)
            assert(!matches(apics[i], 0xffu));

        // Flat model (DFR=0xf0000000): assign logical IDs 0x01, 0x02, 0x04, 0x08.
        for (uint32_t i = 0u; i < 4u; ++i) {
            assert(apics[i].wr(syle::vlapic::reg_dfr, UINT32_C(0xf0000000)));
            assert(apics[i].wr(syle::vlapic::reg_ldr, UINT32_C(1) << (24u + i)));
        }
        apics[0].set_tpr(0x80u);
        apics[1].set_tpr(0x60u);
        apics[2].set_tpr(0x20u); // Lowest PPR among {0,1,2,3}
        apics[3].set_tpr(0x40u);
        uint32_t best = 4u;
        uint8_t best_ppr = 0xffu;
        for (uint32_t i = 0u; i < 4u; ++i) {
            if (!matches(apics[i], 0x0fu))
                continue;
            if (best == 4u || apics[i].ppr() < best_ppr) {
                best = i;
                best_ppr = apics[i].ppr();
            }
        }
        assert(best == 2u && best_ppr == 0x20u);

        // Cluster model (DFR=0x00000000): cluster 1 bit 0 on CPU 1, cluster 2 bit 0 on CPU 2.
        assert(apics[1].wr(syle::vlapic::reg_dfr, 0u));
        assert(apics[1].wr(syle::vlapic::reg_ldr, UINT32_C(0x11000000)));
        assert(apics[2].wr(syle::vlapic::reg_dfr, 0u));
        assert(apics[2].wr(syle::vlapic::reg_ldr, UINT32_C(0x21000000)));
        assert(matches(apics[1], 0x11u) && !matches(apics[2], 0x11u));
        assert(!matches(apics[1], 0x21u) && matches(apics[2], 0x21u));
    }

    void test_custom_plat_conf_bus_and_firmware_stubs() {
        syle::vm_devices::plat_conf cfg{};
        cfg.lapic_base = UINT64_C(0xfef00000);
        cfg.ioapic_base = UINT64_C(0xfec20000);
        cfg.hpet_base = UINT64_C(0xfed20000);
        cfg.tpm_mmio_base = UINT64_C(0xfed50000);
        cfg.port92_port = 0x94u;
        cfg.cpuhp_base_port = 0xaf10u;
        cfg.cpuhp_cmd_port = 0xaf15u;
        assert(cfg.valid());

        syle::bus b{};
        assert(b.set_platform_config(cfg));
        assert(b.platform_config().ioapic_base == cfg.ioapic_base);
        assert(b.platform_config().hpet_base == cfg.hpet_base);

        // 1. pc_firmware IOAPIC/HPET routes follow plat_conf, not fixed PC addresses.
        syle::vm_devices::pc_firmware fw{};
        hpet_irq_ctx irq{};
        fw.init({.platform = cfg, .vcpu_count = 1u, .clock_ctx = &irq, .now_ns = hpet_now,
                 .irq_ctx = &irq, .ioapic_deliver = hpet_deliver});
        assert(fw.register_on(b));

        uint64_t val = 0u;
        assert(b.mmio_tx(UINT64_C(0xfec00000), 4u, false, val) == syle::io_status::rejected);
        assert(b.mmio_tx(UINT64_C(0xfed00000), 4u, false, val) == syle::io_status::rejected);
        assert(b.mmio_tx(cfg.ioapic_base + 0x10u, 4u, false, val) == syle::io_status::ok);
        assert(b.mmio_tx(cfg.hpet_base, 4u, false, val) == syle::io_status::ok);
        fw.unregister_from(b);
    }

}  // namespace

int main() {
    test_uart_staged_publish_and_rollback();
    test_pc_firmware_reset_port();
    test_cascaded_pic();
    test_pic_lapic_aeoi();
    test_hpet_interrupt_status_is_w1c_and_latched();
    test_invalid_platform_irq_routes_are_rejected();
    test_firmware_rejects_duplicate_registration_and_init();
    test_unregister_failure_retains_registration_state();
    test_uart_runtime_irq_retry_contract();
    test_vlapic_tpr_threshold_and_logical_ppr_routing();
    test_custom_plat_conf_bus_and_firmware_stubs();
    std::puts("vm_pio_devices: PASS");
    return 0;
}
