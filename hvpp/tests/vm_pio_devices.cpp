#include <cassert>
#include <cstdint>
#include <cstdio>

#include "../vm/bus.hpp"
#include "../vm/devices/uart/runtime.h"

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

}  // namespace

int main() {
    test_uart_staged_publish_and_rollback();
    test_uart_runtime_irq_retry_contract();
    std::puts("vm_pio_devices: PASS");
    return 0;
}
