#include "vdev.hpp"

namespace syle::vm_devices {

    namespace {
        struct hpet_irq_ctx {
                const vdev *self;
                const irq_sink *sink;
        };

        bool pulse_hpet_gsi3(void *ctx) {
            const auto *h = static_cast<const hpet_irq_ctx *>(ctx);
            if (!h || !h->self || !h->sink || !h->sink->raise_irq)
                return false;
            h->sink->raise_irq(h->sink->ctx, 3u, true);
            if (h->self->failed())
                return false;
            h->sink->raise_irq(h->sink->ctx, 3u, false);
            return !h->self->failed();
        }

        struct hpet_mmio_ctx {
                const vdev *self;
                void *commit_ctx;
                bool (*commit_insn)(void *, uint64_t);
                uint64_t *out_value;
                bool write;
        };

        bool commit_hpet_mmio(void *raw, uint64_t result_value) {
            auto *c = static_cast<hpet_mmio_ctx *>(raw);
            if (!c || !c->commit_insn || !c->self)
                return false;
            const bool ok = c->commit_insn(c->commit_ctx, result_value);
            if (!ok || c->self->failed())
                return false;
            if (!c->write && c->out_value) {
                *c->out_value = result_value;
            }
            return true;
        }
    }  // namespace

    bool vdev::bind(const device_bindings &devs, const irq_sink &sink) noexcept {
        if (_tx.is_busy() || failed())
            return false;
        _devs = devs;
        _sink = sink;
        _quiesced = false;
        return true;
    }

    bool vdev::failed() const noexcept {
        return _tx.is_failed() || (_devs.pit2 && _devs.pit2->failed) || (_devs.pic && _devs.pic->failed) ||
               (_devs.legacy && !lpd_valid(_devs.legacy)) || (_devs.hpet_guard && _devs.hpet_guard->failed) ||
               (_devs.hpet_deliv && _devs.hpet_deliv->failed);
    }

    bool vdev::quiesce() noexcept {
        if (_tx.is_busy())
            return false;
        _quiesced = true;
        return !failed();
    }

    bool vdev::poll(uint64_t vm_now_ticks, uint64_t vm_now_100ns, uint32_t cpu_id) noexcept {
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return false;
        if (_quiesced || failed()) {
            guard.commit();
            return false;
        }
        if (_devs.pit2 && !lpit2_advance(_devs.pit2, vm_now_ticks)) {
            return false;
        }
        if (_devs.hpet && _devs.hpet_deliv) {
            hpet_irq_ctx irq{this, &_sink};
            if (!hpet_poll_deliver(_devs.hpet, _devs.hpet_deliv, vm_now_100ns, &irq, pulse_hpet_gsi3)) {
                return false;
            }
        }
        if (failed())
            return false;
        guard.commit();
        return true;
    }

    io_tx_status vdev::handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t &value, uint64_t vm_now_100ns,
                                   void *commit_ctx, bool (*commit_insn)(void *, uint64_t), uint32_t cpu_id) noexcept {
        if (!commit_insn)
            return io_tx_status::rejected;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return io_tx_status::fatal;
        if (_quiesced || failed()) {
            guard.commit();
            return io_tx_status::rejected;
        }

        if (_devs.hpet && _devs.hpet_guard && gpa >= hpet_mmio_base && gpa < hpet_mmio_base + hpet_mmio_size) {
            const unsigned offset = static_cast<unsigned>(gpa - hpet_mmio_base);
            hpet_mmio_ctx ctx{this, commit_ctx, commit_insn, &value, write};
            const bool ok = hpet_access_commit(_devs.hpet, _devs.hpet_guard, vm_now_100ns, offset, width, write, value,
                                               &ctx, commit_hpet_mmio);
            if (_devs.hpet_guard->failed || failed()) {
                return io_tx_status::fatal; /* atomic_tx_guard destructor latches failed */
            }
            guard.commit();
            return ok ? io_tx_status::committed : io_tx_status::rejected;
        }

        guard.commit();
        return io_tx_status::rejected;
    }

    io_tx_status vdev::handle_pio(const pio_exit &ex, uint64_t &rax, uint64_t rdx, uint64_t vm_now_ticks,
                                  uint64_t guest_rflags, void *rip_ctx, bool (*commit_rip)(void *, uint64_t),
                                  uint32_t cpu_id) noexcept {
        if (!commit_rip)
            return io_tx_status::rejected;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return io_tx_status::fatal;
        if (_quiesced || failed()) {
            guard.commit();
            return io_tx_status::rejected;
        }

        pio_decoded peek{};
        if (!decode_pio_byte(ex, rdx, true, peek)) {
            guard.commit();
            return io_tx_status::rejected;
        }

        auto commit = [&](uint64_t next_rip) {
            const bool ok = commit_rip(rip_ctx, next_rip);
            return ok && !failed(); /* Reentry/device failure must not publish the staged copy. */
        };
        io_tx_status st = io_tx_status::rejected;
        bool local_fail = false;

        /* 1. PIT Channel 2 (0x42, 0x43 ch2, 0x61) */
        if (_devs.pit2 &&
            (peek.port == 0x42 || peek.port == 0x61 || (peek.port == 0x43 && peek.write && ((rax >> 6) & 3) == 2))) {
            st = retire_pio_byte(
                *_devs.pit2, _devs.pit2->failed, rax, rdx, ex, true,
                [vm_now_ticks](lpit2 &next, const pio_decoded &req, uint8_t &val) {
                    return lpit2_access(&next, req.port, req.write, &val, vm_now_ticks);
                },
                commit);
        }
        /* 2. COM1 UART (0x3F8..0x3FF) */
        else if (_devs.uart && peek.port >= 0x3f8 && peek.port <= 0x3ff) {
            bool irq_level = false;
            st = retire_pio_byte(
                *_devs.uart, local_fail, rax, rdx, ex, false,
                [&irq_level](linux_uart &next, const pio_decoded &req, uint8_t &val) {
                    if (!linux_uart_access(&next, req.port - 0x3f8, req.write, &val))
                        return false;
                    irq_level = linux_uart_irq_level(&next);
                    return true;
                },
                commit);
            if (st == io_tx_status::committed && _sink.raise_irq) {
                _sink.raise_irq(_sink.ctx, 4u, irq_level);
            }
        }
        /* 3. Masked PIC (0x20, 0x21, 0xA0, 0xA1) */
        else if (_devs.pic && (peek.port == 0x20 || peek.port == 0x21 || peek.port == 0xA0 || peek.port == 0xA1)) {
            if (!lpic_entry_ok(_devs.pic, guest_rflags)) {
                _devs.pic->failed = true;
                return io_tx_status::fatal;
            }
            st = retire_pio_byte(
                *_devs.pic, _devs.pic->failed, rax, rdx, ex, true,
                [guest_rflags](lpic_state &next, const pio_decoded &req, uint8_t &val) {
                    return lpic_access(&next, req.port, req.write, &val, guest_rflags);
                },
                commit);
        }
        /* 4. Legacy ISA domain fallback (PIC/PIT0/COM1) */
        else if (_devs.legacy && lpd_valid(_devs.legacy) && !_devs.legacy->master.reserved.serial) {
            const bool is_uart = (peek.port >= 0x3f8 && peek.port <= 0x3ff);
            st = retire_pio_byte(
                *_devs.legacy, local_fail, rax, rdx, ex, !is_uart,
                [guest_rflags, vm_now_ticks, is_uart](lpd_domain &next, const pio_decoded &req, uint8_t &val) {
                    lpd_bind(&next);
                    if (is_uart)
                        return lpd_uart_access(&next, req.port, req.write, &val);
                    if (req.port >= 0x40 && req.port <= 0x43)
                        return lpd_pit_access(&next, vm_now_ticks, req.port, req.write, &val);
                    return lpd_pic_access(&next, req.port, req.write, &val, guest_rflags);
                },
                commit);
            if (st == io_tx_status::committed) {
                lpd_bind(_devs.legacy);
            }
        }

        if (local_fail || st == io_tx_status::fatal || failed()) {
            return io_tx_status::fatal; /* atomic_tx_guard destructor latches failed */
        }
        guard.commit();
        return st;
    }

}  // namespace syle::vm_devices
