#include <cassert>
#include <cstdint>
#include <cstdio>

#include "../vm/bus.hpp"
#include "../vm/devices/legacy_isa.h"
#include "../vm/devices/pic/masked.h"
#include "../vm/devices/uart/runtime.h"

namespace {

    struct lpd_bus_ctx {
            lpd_domain live{};
            lpd_domain staged{};
            bool stage_active{};
            uint64_t next_tx_id{1u};
            uint64_t active_tx_id{};
    };

    syle::io_status lpd_uart_stage(void *raw, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                   uint64_t &out_tx_id) noexcept {
        auto &ctx = *static_cast<lpd_bus_ctx *>(raw);
        if (width != 1u || ctx.stage_active) {
            return syle::io_status::rejected;
        }
        ctx.staged = ctx.live;
        lpd_bind(&ctx.staged);
        uint8_t byte = write ? static_cast<uint8_t>(val & 0xffu) : 0u;
        if (!lpd_uart_access(&ctx.staged, port, write, &byte)) {
            return syle::io_status::rejected;
        }
        if (!write) {
            val = byte;
        }
        ctx.stage_active = true;
        ctx.active_tx_id = ctx.next_tx_id++;
        out_tx_id = ctx.active_tx_id;
        return syle::io_status::ok;
    }

    void lpd_uart_commit(void *raw, uint64_t tx_id, bool publish) noexcept {
        auto &ctx = *static_cast<lpd_bus_ctx *>(raw);
        if (!ctx.stage_active || tx_id != ctx.active_tx_id) {
            return;
        }
        if (publish) {
            ctx.live = ctx.staged;
            lpd_bind(&ctx.live);
        }
        ctx.stage_active = false;
        ctx.active_tx_id = 0u;
    }

    syle::io_status lpd_pic_stage(void *raw, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                  uint64_t &out_tx_id) noexcept {
        auto &ctx = *static_cast<lpd_bus_ctx *>(raw);
        if (width != 1u || ctx.stage_active) {
            return syle::io_status::rejected;
        }
        ctx.staged = ctx.live;
        lpd_bind(&ctx.staged);
        uint8_t byte = write ? static_cast<uint8_t>(val & 0xffu) : 0u;
        if (!lpd_pic_access(&ctx.staged, port, write, &byte, 0x2u)) {
            return syle::io_status::rejected;
        }
        if (!write) {
            val = byte;
        }
        ctx.stage_active = true;
        ctx.active_tx_id = ctx.next_tx_id++;
        out_tx_id = ctx.active_tx_id;
        return syle::io_status::ok;
    }

    void lpd_pic_commit(void *raw, uint64_t tx_id, bool publish) noexcept {
        auto &ctx = *static_cast<lpd_bus_ctx *>(raw);
        if (!ctx.stage_active || tx_id != ctx.active_tx_id) {
            return;
        }
        if (publish) {
            ctx.live = ctx.staged;
            lpd_bind(&ctx.live);
        }
        ctx.stage_active = false;
        ctx.active_tx_id = 0u;
    }

    struct uart_irq_mock {
            bool fail_sync{};
            unsigned sync_calls{};
            bool last_level{};
    };

    bool mock_uart_sync_irq(void *raw, unsigned irq, bool level) noexcept {
        auto &m = *static_cast<uart_irq_mock *>(raw);
        ++m.sync_calls;
        if (irq != 4u) {
            return false;
        }
        m.last_level = level;
        return !m.fail_sync;
    }

    void test_uart_lcr_and_read_non_publish() {
        lpd_bus_ctx ctx{};
        assert(lpd_init(&ctx.live, 1000u));
        assert(lpd_valid(&ctx.live));

        syle::bus bus;
        syle::dev_ops uart_ops{};
        uart_ops.pio_stage = lpd_uart_stage;
        uart_ops.pio_commit = lpd_uart_commit;
        assert(bus.register_pio(0x3f8u, 8u, &ctx, &uart_ops));

        syle::bus::staged_pio st{};
        bool used_staging = false;
        uint64_t val = 0x41u;

        // 1. Rejected width leaves device state untouched and no stage active.
        assert(bus.pio_stage(0x3f8u, 2u, true, val, st, used_staging) == syle::io_status::rejected);
        assert(!ctx.stage_active);

        // 2. Stage LCR write (0x83, DLAB=1), then abort publish=false -> live LCR unchanged (0x00).
        val = 0x83u;
        assert(bus.pio_stage(0x3f8u + 3u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        assert(used_staging && ctx.stage_active);
        bus.pio_finish(st, false);
        assert(!ctx.stage_active);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 3u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert((val & 0xffu) == 0x00u);

        // 3. Commit LCR=0x83 (DLAB=1), program DLL=0x0c / DLM=0x00, then clear DLAB to 0x03 (8N1).
        val = 0x83u;
        assert(bus.pio_stage(0x3f8u + 3u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        val = 0x0cu;
        assert(bus.pio_stage(0x3f8u + 0u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        val = 0x00u;
        assert(bus.pio_stage(0x3f8u + 1u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        val = 0x03u;
        assert(bus.pio_stage(0x3f8u + 3u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert(ctx.live.uart.uart.dll == 0x0cu && ctx.live.uart.uart.dlm == 0x00u &&
               ctx.live.uart.uart.lcr == 0x03u);

        // 4. Break bit in LCR (0x40) rejected cleanly (io_status::rejected, matching production) without mutating live LCR.
        val = 0x43u;
        assert(bus.pio_stage(0x3f8u + 3u, 1u, true, val, st, used_staging) == syle::io_status::rejected);
        assert(!ctx.stage_active && ctx.live.uart.uart.lcr == 0x03u);

        // 5. RBR read non-publish: RX byte staged-read with publish=false must NOT consume live RX FIFO.
        bool accepted = false;
        assert(lpd_send(&ctx.live, 'R', &accepted));
        assert(accepted);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 0u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0xffu) == 'R');
        bus.pio_finish(st, false);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 5u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert((val & 0x01u) == 0x01u);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 0u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert((val & 0xffu) == 'R');

        // 6. LSR (OE), MSR (modem_delta), and IIR (tx_pending) read non-publish side effects:
        //    publish=false must preserve live flags; publish=true clears them.
        val = 0x07u;  // Enable 16-byte RX/TX FIFO via FCR before testing 16-byte overrun
        assert(bus.pio_stage(0x3f8u + 2u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        for (unsigned i = 0u; i < LUART_CAPACITY; ++i) {
            assert(lpd_send(&ctx.live, static_cast<uint8_t>('A' + i), &accepted));
            assert(accepted);
        }
        assert(lpd_send(&ctx.live, '!', &accepted));
        assert(!accepted && ctx.live.uart.uart.overrun);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 5u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x02u) == 0x02u);
        bus.pio_finish(st, false);
        assert(ctx.live.uart.uart.overrun);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 5u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x02u) == 0x02u);
        bus.pio_finish(st, true);
        assert(!ctx.live.uart.uart.overrun);

        assert(lurt_modem(&ctx.live.uart, 0x10u) == LURT_COMMITTED);
        assert((ctx.live.uart.uart.modem_delta & 0x01u) == 0x01u);
        val = 0u;
        assert(bus.pio_stage(0x3f8u + 6u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x01u) == 0x01u);
        bus.pio_finish(st, false);
        assert((ctx.live.uart.uart.modem_delta & 0x01u) == 0x01u);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 6u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x01u) == 0x01u);
        bus.pio_finish(st, true);
        assert(ctx.live.uart.uart.modem_delta == 0u);

        // Drain RX FIFO, enable THRE interrupt (IER=0x02), write THR -> tx_pending=true, then test IIR non-publish.
        for (unsigned i = 0u; i < LUART_CAPACITY; ++i) {
            val = 0u;
            assert(bus.pio_stage(0x3f8u + 0u, 1u, false, val, st, used_staging) == syle::io_status::ok);
            bus.pio_finish(st, true);
        }
        val = 0x02u;
        assert(bus.pio_stage(0x3f8u + 1u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        val = 'T';
        assert(bus.pio_stage(0x3f8u + 0u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        bool avail = false;
        uint8_t tx_ch = 0u;
        assert(lpd_recv(&ctx.live, &avail, &tx_ch) && avail && tx_ch == 'T');
        assert(ctx.live.uart.uart.tx_pending);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 2u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x0fu) == 0x02u);
        bus.pio_finish(st, false);
        assert(ctx.live.uart.uart.tx_pending);

        val = 0u;
        assert(bus.pio_stage(0x3f8u + 2u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        assert((val & 0x0fu) == 0x02u);
        bus.pio_finish(st, true);
        assert(!ctx.live.uart.uart.tx_pending);
    }

    void test_uart_fractional_clock_and_zero_divisor() {
        lpd_domain d{};
        assert(lpd_init(&d, 1000u));

        // 1. Zero divisor (DLL=0, DLM=0) with 8N1 & FIFO trigger=4 (FCR=0x47), 1 RX byte:
        //    lpd_tick must keep uart_fraction == 0 and never advance rx_idle.
        uint8_t v = 0x03u;
        assert(lpd_uart_access(&d, 0x3fbu, true, &v));  // LCR = 8N1
        v = 0x47u;
        assert(lpd_uart_access(&d, 0x3fau, true, &v));  // FCR = FIFO enable + clear + trigger 4
        v = 0x01u;
        assert(lpd_uart_access(&d, 0x3f9u, true, &v));  // IER = RX data available
        v = 0x08u;
        assert(lpd_uart_access(&d, 0x3fcu, true, &v));  // MCR = OUT2
        bool accepted = false;
        assert(lpd_send(&d, 'Q', &accepted) && accepted);

        assert(lpd_tick(&d, 100000u));
        assert(d.uart_fraction == 0u && d.uart.uart.rx_idle == 0u && !linux_uart_irq_level(&d.uart.uart));

        // 2. 8N1 divisor=1 (DLL=1, DLM=0): period = 1193182 * 1 * 20 = 23863640, 4*period = 95454560.
        //    Exact 1-tick timeout boundary: 414 * 230400 = 95385600 < 4*period (NO timeout),
        //    415 * 230400 = 95616000 >= 4*period (timeout fires!).
        v = 0x83u;
        assert(lpd_uart_access(&d, 0x3fbu, true, &v));
        v = 0x01u;
        assert(lpd_uart_access(&d, 0x3f8u, true, &v));
        v = 0x00u;
        assert(lpd_uart_access(&d, 0x3f9u, true, &v));
        v = 0x03u;
        assert(lpd_uart_access(&d, 0x3fbu, true, &v));

        assert(lpd_tick(&d, 100000u + 103u));
        assert(d.uart.uart.rx_idle == 0u && d.uart_fraction == UINT64_C(23731200));
        assert(lpd_tick(&d, 100000u + 104u));
        assert(d.uart.uart.rx_idle == 1u && d.uart_fraction == UINT64_C(97960));

        assert(lpd_tick(&d, 100000u + 414u));
        assert(d.uart.uart.rx_idle == 3u && !linux_uart_irq_level(&d.uart.uart));
        v = 0u;
        assert(lpd_uart_access(&d, 0x3fau, false, &v));
        assert((v & 0x0fu) == 0x01u);

        assert(lpd_tick(&d, 100000u + 415u));
        assert(d.uart.uart.rx_idle == 4u && d.uart_fraction == 0u && linux_uart_irq_level(&d.uart.uart));
        v = 0u;
        assert(lpd_uart_access(&d, 0x3fau, false, &v));
        assert((v & 0x0fu) == 0x0cu);

        // 3. Saturation at rx_idle == 4 with large delta keeps rx_idle == 4 and uart_fraction == 0.
        assert(lpd_tick(&d, 100000u + 1000000u));
        assert(d.uart.uart.rx_idle == 4u && d.uart_fraction == 0u);

        // 4. Non-8N1 frame format + non-zero divisor (8E2: LCR=0x1f -> 24 half-bits, divisor=2 -> period=57272736,
        //    4*period = 229090944): 994 * 230400 = 229017600 < 4*period (NO timeout), 995 -> timeout!
        lpd_domain d2{};
        assert(lpd_init(&d2, 1000u));
        v = 0x9fu;  // DLAB=1, 8E2
        assert(lpd_uart_access(&d2, 0x3fbu, true, &v));
        v = 0x02u;
        assert(lpd_uart_access(&d2, 0x3f8u, true, &v));
        v = 0x00u;
        assert(lpd_uart_access(&d2, 0x3f9u, true, &v));
        v = 0x1fu;  // DLAB=0, 8E2
        assert(lpd_uart_access(&d2, 0x3fbu, true, &v));
        v = 0x47u;
        assert(lpd_uart_access(&d2, 0x3fau, true, &v));
        v = 0x01u;
        assert(lpd_uart_access(&d2, 0x3f9u, true, &v));
        v = 0x08u;
        assert(lpd_uart_access(&d2, 0x3fcu, true, &v));
        assert(lpd_send(&d2, 'M', &accepted) && accepted);

        assert(lpd_tick(&d2, 994u));
        assert(d2.uart.uart.rx_idle == 3u && !linux_uart_irq_level(&d2.uart.uart));
        assert(lpd_tick(&d2, 995u));
        assert(d2.uart.uart.rx_idle == 4u && d2.uart_fraction == 0u && linux_uart_irq_level(&d2.uart.uart));
        v = 0u;
        assert(lpd_uart_access(&d2, 0x3fau, false, &v));
        assert((v & 0x0fu) == 0x0cu);
    }

    void test_pic_masking_and_isa_clock() {
        lpd_bus_ctx ctx{};
        assert(lpd_init(&ctx.live, 1000u));
        assert(lpd_entry_ok(&ctx.live, 0x2u));

        syle::bus bus;
        syle::dev_ops pic_ops{};
        pic_ops.pio_stage = lpd_pic_stage;
        pic_ops.pio_commit = lpd_pic_commit;
        assert(bus.register_pio(0x20u, 2u, &ctx, &pic_ops));
        assert(bus.register_pio(0xa0u, 2u, &ctx, &pic_ops));

        syle::bus::staged_pio st{};
        bool used_staging = false;
        uint64_t val = 0u;

        // 1. PIC master & slave ICW1-ICW4 initialization via two-phase PIO.
        const uint16_t init_ports[] = {0x20u, 0x21u, 0x21u, 0x21u, 0xa0u, 0xa1u, 0xa1u, 0xa1u};
        const uint8_t init_vals[] = {0x11u, 0x20u, 0x04u, 0x01u, 0x11u, 0x28u, 0x02u, 0x01u};
        for (size_t i = 0; i < 8; ++i) {
            val = init_vals[i];
            assert(bus.pio_stage(init_ports[i], 1u, true, val, st, used_staging) == syle::io_status::ok);
            bus.pio_finish(st, true);
        }

        // 2. Staged OCW1 mask write with publish=false leaves live IMR intact.
        val = 0xffu;
        assert(bus.pio_stage(0x21u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, false);
        val = 0u;
        assert(bus.pio_stage(0x21u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert((val & 0xffu) == 0x00u);

        // 3. Commit master mask (0xef: IRQ4 unmasked, others masked) & slave mask (0xff).
        val = 0xefu;
        assert(bus.pio_stage(0x21u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        val = 0xffu;
        assert(bus.pio_stage(0xa1u, 1u, true, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert(ctx.live.master.imr == 0xefu && ctx.live.slave.slave == 0xffu);

        val = 0u;
        assert(bus.pio_stage(0x21u, 1u, false, val, st, used_staging) == syle::io_status::ok);
        bus.pio_finish(st, true);
        assert((val & 0xffu) == 0xefu);

        // 4. ISA clock + PIT0 + UART TX drain via lpd_tick / lpd_pit_access / lpd_recv.
        uint8_t pit_cmd = 0x34u;  // channel 0, lobyte/hibyte, mode 2
        assert(lpd_pit_access(&ctx.live, 1000u, 0x43u, true, &pit_cmd));
        uint8_t pit_lo = 0x00u, pit_hi = 0x10u;
        assert(lpd_pit_access(&ctx.live, 1000u, 0x40u, true, &pit_lo));
        assert(lpd_pit_access(&ctx.live, 1000u, 0x40u, true, &pit_hi));

        uint8_t lcr = 0x03u;
        assert(lpd_uart_access(&ctx.live, 0x3fbu, true, &lcr));
        uint8_t thr = 'K';
        assert(lpd_uart_access(&ctx.live, 0x3f8u, true, &thr));
        assert(lpd_tick(&ctx.live, 5000000u));
        assert(lpd_sync(&ctx.live));

        bool avail = false;
        uint8_t out_ch = 0u;
        assert(lpd_recv(&ctx.live, &avail, &out_ch));
        assert(avail && out_ch == 'K');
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

    void test_masked_pic_standalone() {
        lpic_state pic{};
        lpic_init(&pic);
        uint8_t v = 0xffu;
        assert(lpic_access(&pic, 0x21u, true, &v, 0x2u));
        assert(pic.master == 0xffu);
        v = 0u;
        assert(lpic_access(&pic, 0x21u, false, &v, 0x2u));
        assert(v == 0xffu);
        assert(lpic_entry_ok(&pic, 0x2u));
    }

}  // namespace

int main() {
    test_uart_lcr_and_read_non_publish();
    test_uart_fractional_clock_and_zero_divisor();
    test_pic_masking_and_isa_clock();
    test_uart_runtime_irq_retry_contract();
    test_masked_pic_standalone();
    std::puts("vm_pio_devices: PASS");
    return 0;
}
