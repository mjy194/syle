#include "vdev.hpp"
#include "../vm.hpp"
#include "../bus_binding.hpp"
#include "../vclock.hpp"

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

        void bus_sample_time(vm_detail::bus_binding::vdev_adapter &ctx, uint64_t &pit_ticks,
                             uint64_t &hpet_100ns) noexcept {
            uint64_t now_ns = ctx.now_ns;
            if (ctx.clock && ctx.clock->started()) {
                uint64_t sampled = 0;
                if (ctx.clock->now_ns(sampled))
                    now_ns = sampled;
            }
            const uint64_t secs = now_ns / UINT64_C(1000000000);
            const uint64_t rem_ns = now_ns % UINT64_C(1000000000);
            pit_ticks = secs * UINT64_C(1193182) + (rem_ns * UINT64_C(1193182)) / UINT64_C(1000000000);
            hpet_100ns = now_ns / 100u;
        }

        bool bus_pio_forward(const vm_detail::bus_binding &b, uint64_t port, uint8_t width, bool write,
                             uint64_t &val) noexcept {
            auto &ctx = const_cast<vm_detail::bus_binding &>(b).vdev_ctx;
            if (!ctx.dev || (width != 1u && width != 2u && width != 4u))
                return false;
            uint64_t pit_ticks = 0, hpet_100ns = 0;
            bus_sample_time(ctx, pit_ticks, hpet_100ns);
            const uint32_t size = static_cast<uint32_t>(width - 1u);
            const pio_exit ex{0x1000u, (port << 16) | (write ? 0u : 8u) | size, 1u, 0u, 30u};
            auto commit = [](void *, uint64_t) -> bool { return true; };
            return ctx.dev->handle_pio(ex, val, port, pit_ticks, 0x202u, nullptr, commit) == io_tx_status::committed;
        }

        bool bus_mmio_forward(const vm_detail::bus_binding &b, uint64_t gpa, uint8_t width, bool write,
                              uint64_t &val) noexcept {
            auto &ctx = const_cast<vm_detail::bus_binding &>(b).vdev_ctx;
            if (!ctx.dev)
                return false;
            uint64_t pit_ticks = 0, hpet_100ns = 0;
            bus_sample_time(ctx, pit_ticks, hpet_100ns);
            auto commit = [](void *, uint64_t) -> bool { return true; };
            return ctx.dev->handle_mmio(gpa, width, write, val, hpet_100ns, nullptr, commit) ==
                   io_tx_status::committed;
        }

        bool bus_tick_forward(const vm_detail::bus_binding &b, uint64_t now) noexcept {
            auto &ctx = const_cast<vm_detail::bus_binding &>(b).vdev_ctx;
            if (!ctx.dev)
                return false;
            ctx.now_ns = now;
            ctx.dev->set_bus_time(now);
            uint64_t pit_ticks = 0, hpet_100ns = 0;
            bus_sample_time(ctx, pit_ticks, hpet_100ns);
            return ctx.dev->poll(pit_ticks, hpet_100ns);
        }

        uint64_t width_mask(uint8_t width) noexcept {
            return width == 4u ? UINT64_C(0xffffffff) : width == 2u ? UINT64_C(0xffff) : UINT64_C(0xff);
        }

        template <typename State, typename Fn>
        io_tx_status retire_scalar_state(State &dev, bool &failed_flag, const pio_scalar_decoded &req, uint64_t &rax,
                                         uint64_t next_rip, void *rip_ctx, bool (*commit_rip)(void *, uint64_t),
                                         Fn &&fn) noexcept {
            if (failed_flag)
                return io_tx_status::rejected;
            State staged = dev;
            uint64_t val = rax & width_mask(req.width);
            if (!fn(staged, req, val))
                return failed_flag ? io_tx_status::fatal : io_tx_status::rejected;
            if (!commit_rip(rip_ctx, next_rip) || failed_flag) {
                failed_flag = true;
                return io_tx_status::fatal;
            }
            dev = staged;
            if (!req.write) {
                if (req.width == 4u) {
                    rax = static_cast<uint32_t>(val);
                } else {
                    const uint64_t m = width_mask(req.width);
                    rax = (rax & ~m) | (val & m);
                }
            }
            return io_tx_status::committed;
        }

        bool default_ioapic_mmio(routed_ioapic_state &state, uint64_t offset, unsigned width, bool write,
                                 uint64_t &value, void *commit_ctx, bool (*commit_insn)(void *, uint64_t)) noexcept {
            if (width != 4u || (offset & 3u))
                return false;
            routed_ioapic_state staged = state;
            uint32_t reg = static_cast<uint32_t>(value);
            if (ioapic_mmio(&staged.io, offset, width, write, &reg) != DEVICE_HANDLED)
                return false;
            if (!commit_insn(commit_ctx, write ? value : reg))
                return false;
            state = staged;
            if (!write)
                value = reg;
            return true;
        }

        enum class active_disk_kind : uint8_t { none, readonly, writable };

        bool rw_disk_mounted(const vrwt *rw) noexcept {
            return rw && rw->disk.sectors != 0u && rw->disk.read && rw->disk.write && rw->disk.flush &&
                   rw->io.admit && rw->io.read && rw->io.write && rw->io.release;
        }

        bool ro_disk_mounted(const vrt *ro) noexcept {
            return ro && ro->disk && ro->disk_size != 0u &&
                   ro->io.admit && ro->io.read && ro->io.write && ro->io.release;
        }

        active_disk_kind select_active_disk(const device_bindings &devs) noexcept {
            const bool rw_ok = rw_disk_mounted(devs.disk_writable);
            const bool ro_ok = ro_disk_mounted(devs.disk_readonly);
            if (rw_ok)
                return active_disk_kind::writable;
            if (ro_ok)
                return active_disk_kind::readonly;
            return active_disk_kind::none;
        }

        bool claims_rw_disk(const vrwt *rw, uint16_t port) noexcept {
            if (!rw_disk_mounted(rw) || rw->probe || !rw->bar || !(rw->command & 1u))
                return false;
            return port >= rw->bar && static_cast<uint32_t>(port) - rw->bar < 64u;
        }

        bool claims_ro_disk(const vrt *ro, uint16_t port) noexcept {
            if (!ro_disk_mounted(ro) || ro->probe || !ro->bar || !(ro->command & 1u))
                return false;
            return port >= ro->bar && static_cast<uint32_t>(port) - ro->bar < 64u;
        }

        bool claims_active_disk(const device_bindings &devs, uint16_t port) noexcept {
            const active_disk_kind kind = select_active_disk(devs);
            if (kind == active_disk_kind::writable)
                return claims_rw_disk(devs.disk_writable, port);
            if (kind == active_disk_kind::readonly)
                return claims_ro_disk(devs.disk_readonly, port);
            return false;
        }

        bool pci_host_bridge_read(unsigned off, uint8_t width, uint64_t &val) noexcept {
            static constexpr uint8_t header[16] = {0x86, 0x80, 0x37, 0x12, 0, 0, 0, 0, 2, 0, 0, 6, 0, 0, 0, 0};
            if (off >= 256u || width > 256u - off)
                return false;
            uint32_t out = 0;
            for (unsigned i = 0; i < width; ++i) {
                const uint8_t b = (off + i < sizeof(header)) ? header[off + i] : 0u;
                out |= static_cast<uint32_t>(b) << (8u * i);
            }
            val = out;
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

    void vdev::attach_bus(syle::bus &b, syle::vm_detail::bus_binding &storage,
                          const syle::vclock *clock, uint64_t initial_ns) noexcept {
        _clock = clock;
        _now_ns = initial_ns;
        _has_now_ns = true;
        storage.vdev_ctx = {this, clock, initial_ns, false};
        storage.context = &storage.vdev_ctx;
        storage.port_access = bus_pio_forward;
        storage.ioapic = bus_mmio_forward;
        storage.hpet = bus_mmio_forward;
        storage.advance = bus_tick_forward;
        storage.tick_failed = &storage.vdev_ctx.tick_failed;
        storage.bind(b);
    }

    uint64_t vdev::pm_ticks_from(uint64_t vm_now_ticks) const noexcept {
        uint64_t now_ns = 0;
        bool have_ns = false;
        if (_clock && _clock->started() && _clock->now_ns(now_ns)) {
            have_ns = true;
        } else if (_has_now_ns) {
            now_ns = _now_ns;
            have_ns = true;
        }
        if (have_ns) {
            const uint64_t secs = now_ns / UINT64_C(1000000000);
            const uint64_t rem_ns = now_ns % UINT64_C(1000000000);
            return secs * UINT64_C(3579545) + (rem_ns * UINT64_C(3579545)) / UINT64_C(1000000000);
        }
        const uint64_t secs = vm_now_ticks / UINT64_C(1193182);
        const uint64_t rem = vm_now_ticks % UINT64_C(1193182);
        return secs * UINT64_C(3579545) + (rem * UINT64_C(3579545)) / UINT64_C(1193182);
    }

    bool vdev::failed() const noexcept {
        return _tx.is_failed() || (_devs.pit2 && _devs.pit2->failed) || (_devs.pic && _devs.pic->failed) ||
               (_devs.legacy && (_devs.legacy != &_state.legacy || _state.legacy_ready) && !lpd_valid(_devs.legacy)) ||
               (_devs.hpet_guard && _devs.hpet_guard->failed) || (_devs.hpet_deliv && _devs.hpet_deliv->failed) ||
               (_devs.post && _devs.post->failed) || (_devs.rtc && _devs.rtc->failed) ||
               (_devs.rtc_guard && _devs.ext.handle_rtc && _devs.rtc_guard->failed) ||
               (_devs.fwcfg && _devs.fwcfg->failed) || (_devs.pci && _devs.pci->failed) ||
               (_devs.console && _devs.console->failed) ||
               (_devs.disk_readonly && _devs.disk_readonly->failed) ||
               (_devs.disk_writable && _devs.disk_writable->failed);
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
        if (_devs.pit2 && (_devs.pit2 != &_state.pit2 || _state.pit2_ready) && !lpit2_advance(_devs.pit2, vm_now_ticks)) {
            return false;
        }
        if (_devs.hpet && _devs.hpet_deliv) {
            hpet_irq_ctx irq{this, &_sink};
            if (!hpet_poll_deliver(_devs.hpet, _devs.hpet_deliv, vm_now_100ns, &irq, pulse_hpet_gsi3)) {
                return false;
            }
        }
        if (_devs.ps2) {
            if (_devs.ext.poll_ps2) {
                if (!_devs.ext.poll_ps2(_devs.ps2, vm_now_ticks, _sink))
                    return false;
            } else if (_sink.raise_irq) {
                if (_devs.ps2->key_pending)
                    _sink.raise_irq(_sink.ctx, 1u, true);
                if (_devs.ps2->aux_count)
                    _sink.raise_irq(_sink.ctx, 12u, true);
            }
        }
        if (_devs.pci) {
            if (_devs.ext.poll_pci) {
                if (!_devs.ext.poll_pci(_devs.pci, _sink))
                    return false;
            } else if (_devs.pci->pm.sci_enabled && _devs.pci->pm.timer_irq_enabled &&
                       _devs.pci->pm.timer_status && _sink.raise_irq) {
                _sink.raise_irq(_sink.ctx, 9u, true);
            }
        }
        if (_devs.console && _devs.ext.poll_console && !_devs.ext.poll_console(_devs.console)) {
            return false;
        }
        if (_devs.block_work && _devs.ext.poll_disk && !_devs.ext.poll_disk(_devs.block_work)) {
            return false;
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

        if (_devs.ioapic && gpa >= ioapic_mmio_base && gpa < ioapic_mmio_base + ioapic_mmio_size) {
            const uint64_t offset = gpa - ioapic_mmio_base;
            const bool ok = _devs.ext.handle_ioapic
                                ? _devs.ext.handle_ioapic(_devs.ioapic, offset, width, write, value, commit_ctx,
                                                          commit_insn)
                                : default_ioapic_mmio(*_devs.ioapic, offset, width, write, value, commit_ctx,
                                                      commit_insn);
            if (failed())
                return io_tx_status::fatal;
            guard.commit();
            return ok ? io_tx_status::committed : io_tx_status::rejected;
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

        pio_scalar_decoded scalar{};
        if (!decode_pio_scalar(ex, rdx, scalar)) {
            guard.commit();
            return io_tx_status::rejected;
        }

        auto commit = [&](uint64_t next_rip) {
            const bool ok = commit_rip(rip_ctx, next_rip);
            return ok && !failed(); /* Reentry/device failure must not publish the staged copy. */
        };
        io_tx_status st = io_tx_status::rejected;
        bool local_fail = false;

        pio_decoded peek{};
        const bool is_byte = decode_pio_byte(ex, rdx, true, peek);

        /* 1. PIT Channel 2 (0x42, 0x43 ch2, 0x61) */
        if (is_byte && _devs.pit2 && (_devs.pit2 != &_state.pit2 || _state.pit2_ready) &&
            (peek.port == 0x42 || peek.port == 0x61 || (peek.port == 0x43 && peek.write && ((rax >> 6) & 3) == 2))) {
            st = retire_pio_byte(
                *_devs.pit2, _devs.pit2->failed, rax, rdx, ex, true,
                [vm_now_ticks](lpit2 &next, const pio_decoded &req, uint8_t &val) {
                    return lpit2_access(&next, req.port, req.write, &val, vm_now_ticks);
                },
                commit);
        }
        /* 2. PS/2 Controller (0x60, 0x64) */
        else if (is_byte && _devs.ps2 && (peek.port == 0x60 || peek.port == 0x64)) {
            if (_devs.ext.handle_ps2) {
                st = _devs.ext.handle_ps2(_devs.ps2, ex, rax, vm_now_ticks, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else {
                st = retire_pio_byte(
                    *_devs.ps2, local_fail, rax, rdx, ex, true,
                    [vm_now_ticks](ps2_controller_state &next, const pio_decoded &req, uint8_t &val) {
                        if (!req.write) {
                            if (req.port == 0x64u) {
                                val = next.reply_status ? static_cast<uint8_t>(next.reply_status | 4u)
                                                        : static_cast<uint8_t>(next.aux_count ? 0x25u : 0x14u);
                            } else if (next.reply_status) {
                                val = next.reply;
                                next.reply_status = 0u;
                            } else if (next.aux_count) {
                                val = next.aux[next.aux_at++];
                                if (!--next.aux_count)
                                    next.aux_at = 0u;
                            } else {
                                val = 0u;
                            }
                            next.last_poll = vm_now_ticks;
                            return true;
                        }
                        if (req.port == 0x64u) {
                            if (val == 0xaau) {
                                next.reply = 0x55u;
                                next.reply_status = 1u;
                            } else if (val == 0xabu) {
                                next.reply = 0x00u;
                                next.reply_status = 1u;
                            } else if (val == 0x20u) {
                                next.reply = next.mode;
                                next.reply_status = 1u;
                            } else if (val == 0x60u || val == 0xd4u) {
                                next.pending = val;
                            } else if (val == 0xa7u) {
                                next.mode |= 0x20u;
                            } else if (val == 0xa8u) {
                                next.mode &= ~UINT8_C(0x20);
                            } else if (val == 0xadu) {
                                next.mode |= 0x10u;
                            } else if (val == 0xaeu) {
                                next.mode &= ~UINT8_C(0x10);
                            }
                            return true;
                        }
                        if (next.pending == 0x60u) {
                            next.mode = val;
                            next.pending = 0u;
                        } else if (next.pending == 0xd4u) {
                            next.pending = 0u;
                        } else if (val == 0xffu) {
                            next.reply = 0xfau;
                            next.reply_status = 1u;
                        }
                        return true;
                    },
                    commit);
            }
        }
        /* 3. COM1 UART (0x3F8..0x3FF) */
        else if (is_byte && _devs.uart && peek.port >= 0x3f8 && peek.port <= 0x3ff) {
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
        /* 4. Masked PIC (0x20, 0x21, 0xA0, 0xA1) */
        else if (is_byte && _devs.pic &&
                 (peek.port == 0x20 || peek.port == 0x21 || peek.port == 0xA0 || peek.port == 0xA1)) {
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
        /* 5. Port 80 POST latch (0x80) */
        else if (is_byte && _devs.post && peek.port == 0x80) {
            if (_devs.ext.handle_post) {
                st = _devs.ext.handle_post(_devs.post, ex, rax, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else {
                st = retire_pio_byte(
                    *_devs.post, _devs.post->failed, rax, rdx, ex, true,
                    [](lp80_state &next, const pio_decoded &req, uint8_t &val) {
                        if (!req.write || next.writes == UINT64_MAX)
                            return false;
                        next.last = val;
                        ++next.writes;
                        return true;
                    },
                    commit);
            }
        }
        /* 6. CMOS / RTC (0x70, 0x71) */
        else if (is_byte && _devs.rtc && _devs.rtc_guard && (peek.port == 0x70 || peek.port == 0x71)) {
            if (_devs.ext.handle_rtc) {
                st = _devs.ext.handle_rtc(_devs.rtc, _devs.rtc_guard, ex, rax, guest_rflags, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else if (!_devs.rtc_guard->failed) {
                st = retire_pio_byte(
                    *_devs.rtc, _devs.rtc->failed, rax, rdx, ex, true,
                    [](fcr_state &next, const pio_decoded &req, uint8_t &val) {
                        if (req.port == 0x70u) {
                            if (!req.write)
                                return false;
                            next.rtc.index = static_cast<uint8_t>(val & 0x7fu);
                            next.rtc.nmi_mask = (val & 0x80u) != 0;
                            return true;
                        }
                        if (req.write) {
                            if (next.rtc.index == 0x0cu)
                                next.rtc.status_c = 0u;
                            return true;
                        }
                        if (next.rtc.index == 0x0cu) {
                            val = next.rtc.status_c;
                            next.rtc.status_c = 0u;
                        } else if (next.rtc.index == 0x34u && next.memory.ready) {
                            val = next.memory.above16_low;
                        } else if (next.rtc.index == 0x35u && next.memory.ready) {
                            val = next.memory.above16_high;
                        } else {
                            val = 0u;
                        }
                        return true;
                    },
                    commit);
            }
        }
        /* 7. fw_cfg (0x510, 0x511, 0x514..0x51B) */
        else if (_devs.fwcfg && (scalar.port == 0x510 || scalar.port == 0x511 ||
                                 (scalar.port >= 0x514 && scalar.port <= 0x51b))) {
            if (_devs.ext.handle_fwcfg) {
                st = _devs.ext.handle_fwcfg(_devs.fwcfg, scalar, rax, ex.rip, ex.len, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else {
                st = retire_scalar_state(
                    *_devs.fwcfg, _devs.fwcfg->failed, scalar, rax, ex.rip + ex.len, rip_ctx, commit_rip,
                    [](fwc_state &next, const pio_scalar_decoded &req, uint64_t &val) {
                        return ffc_io(&next.stream, req.port, req.width, !req.write, &val);
                    });
            }
        }
        /* 8. PCI Serial Console (IO BAR) */
        else if (_devs.console &&
                 (_devs.ext.claims_console_pio ? _devs.ext.claims_console_pio(_devs.console, scalar.port)
                                               : fcon_port(_devs.console, scalar.port))) {
            if (_devs.ext.handle_console) {
                st = _devs.ext.handle_console(_devs.console, scalar, rax, ex.rip, ex.len, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else if (scalar.width == 1u) {
                st = retire_scalar_state(
                    *_devs.console, _devs.console->failed, scalar, rax, ex.rip + ex.len, rip_ctx, commit_rip,
                    [](fcon_state &next, const pio_scalar_decoded &req, uint64_t &val) {
                        const uint32_t base = next.bar & ~UINT32_C(7);
                        uint8_t byte = static_cast<uint8_t>(val);
                        if (!linux_uart_access(&next.uart, static_cast<uint16_t>(req.port - base), req.write, &byte))
                            return false;
                        if (req.write)
                            ++next.writes;
                        else
                            ++next.reads;
                        val = byte;
                        return true;
                    });
            }
        }
        /* 9. Virtio-blk Disk PIO */
        else if ((_devs.disk_readonly || _devs.disk_writable) &&
                 (_devs.ext.claims_disk_pio ? _devs.ext.claims_disk_pio(scalar.port)
                                            : claims_active_disk(_devs, scalar.port))) {
            if (_devs.ext.handle_disk_pio) {
                st = _devs.ext.handle_disk_pio(_devs.disk_readonly, _devs.disk_writable, _devs.disk_access,
                                               _devs.block_work, scalar, rax, ex.rip, ex.len, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else if (select_active_disk(_devs) == active_disk_kind::writable) {
                st = retire_scalar_state(
                    *_devs.disk_writable, _devs.disk_writable->failed, scalar, rax, ex.rip + ex.len, rip_ctx,
                    commit_rip, [](vrwt &next, const pio_scalar_decoded &req, uint64_t &val) {
                        uint32_t v = static_cast<uint32_t>(val);
                        if (!vrwt_io(&next, req.port, req.width, req.write, &v))
                            return false;
                        val = v;
                        return true;
                    });
            } else if (select_active_disk(_devs) == active_disk_kind::readonly) {
                st = retire_scalar_state(
                    *_devs.disk_readonly, _devs.disk_readonly->failed, scalar, rax, ex.rip + ex.len, rip_ctx,
                    commit_rip, [](vrt &next, const pio_scalar_decoded &req, uint64_t &val) {
                        uint32_t v = static_cast<uint32_t>(val);
                        if (!vrt_io(&next, req.port, req.width, req.write, &v))
                            return false;
                        val = v;
                        return true;
                    });
            }
        }
        /* 10. PCI / PIIX PM (0xCF8..0xCFF or PM ports) */
        else if (_devs.pci && ((scalar.port >= 0xcf8 && scalar.port <= 0xcff) ||
                               (scalar.port >= 0xb000 && scalar.port <= 0xb03f))) {
            if (_devs.ext.handle_pci) {
                st = _devs.ext.handle_pci(_devs.pci, scalar, rax, ex.rip, ex.len, vm_now_ticks, rip_ctx, commit_rip)
                         ? io_tx_status::committed
                         : io_tx_status::rejected;
            } else if (scalar.port >= 0xcfcu && scalar.port <= 0xcffu &&
                       (_devs.pci->pci.address & 0x80ffff00u) == 0x80001800u &&
                       select_active_disk(_devs) != active_disk_kind::none) {
                const unsigned off = (_devs.pci->pci.address & 0xfcu) + (scalar.port - 0xcfcu);
                if (select_active_disk(_devs) == active_disk_kind::writable) {
                    st = retire_scalar_state(
                        *_devs.disk_writable, _devs.disk_writable->failed, scalar, rax, ex.rip + ex.len, rip_ctx,
                        commit_rip, [off](vrwt &next, const pio_scalar_decoded &req, uint64_t &val) {
                            uint32_t v = static_cast<uint32_t>(val);
                            if (!vrwt_config(&next, off, req.width, req.write, &v))
                                return false;
                            val = v;
                            return true;
                        });
                } else {
                    st = retire_scalar_state(
                        *_devs.disk_readonly, _devs.disk_readonly->failed, scalar, rax, ex.rip + ex.len, rip_ctx,
                        commit_rip, [off](vrt &next, const pio_scalar_decoded &req, uint64_t &val) {
                            uint32_t v = static_cast<uint32_t>(val);
                            if (!vrt_config(&next, off, req.width, req.write, &v))
                                return false;
                            val = v;
                            return true;
                        });
                }
            } else if (scalar.port >= 0xcfcu && scalar.port <= 0xcffu &&
                       (_devs.pci->pci.address & 0x80ffff00u) == 0x80003800u && _devs.console) {
                const unsigned off = (_devs.pci->pci.address & 0xfcu) + (scalar.port - 0xcfcu);
                st = retire_scalar_state(
                    *_devs.console, _devs.console->failed, scalar, rax, ex.rip + ex.len, rip_ctx, commit_rip,
                    [off](fcon_state &next, const pio_scalar_decoded &req, uint64_t &val) {
                        return fcon_config(&next, off, req.width, !req.write, &val);
                    });
            } else {
                bool poweroff = false;
                const uint64_t pm_ticks = pm_ticks_from(vm_now_ticks);
                st = retire_scalar_state(
                    *_devs.pci, _devs.pci->failed, scalar, rax, ex.rip + ex.len, rip_ctx, commit_rip,
                    [pm_ticks, &poweroff](fpp_state &next, const pio_scalar_decoded &req, uint64_t &val) {
                        if (req.port == 0xcf8u) {
                            if (req.width != 4u)
                                return false;
                            if (req.write)
                                next.pci.address = static_cast<uint32_t>(val) & 0x80fffffcu;
                            else
                                val = next.pci.address;
                            return true;
                        }
                        if (req.port >= 0xcfcu && req.port <= 0xcffu) {
                            if ((req.port & (req.width - 1u)) || req.width > 0xd00u - req.port)
                                return false;
                            if (!(next.pci.address & 0x80000000u) || (next.pci.address & 0x00ffff00u)) {
                                if (!req.write)
                                    val = width_mask(req.width);
                                return true;
                            }
                            const unsigned off = (next.pci.address & 0xfcu) + (req.port - 0xcfcu);
                            return !req.write ? pci_host_bridge_read(off, req.width, val) : false;
                        }
                        if (req.port >= 0xb000u && req.port <= 0xb03fu) {
                            const unsigned off = req.port - 0xb000u;
                            if (off == 0x08u && !req.write && req.width == 4u) {
                                if ((pm_ticks >> 23) != (next.pm.ticks >> 23))
                                    next.pm.timer_status = true;
                                next.pm.ticks = pm_ticks;
                                val = static_cast<uint32_t>(pm_ticks & UINT64_C(0xffffff));
                                return true;
                            }
                            if (off == 0x04u && req.write && (val & 0x2000u)) {
                                next.pm.poweroff = true;
                                poweroff = true;
                                return true;
                            }
                            if (!req.write)
                                val = 0u;
                            return true;
                        }
                        return false;
                    });
                if (st == io_tx_status::committed && poweroff && _sink.request_poweroff) {
                    _sink.request_poweroff(_sink.ctx);
                }
            }
        }
        /* 11. Legacy ISA domain fallback (PIC/PIT0/COM1) */
        else if (is_byte && _devs.legacy && lpd_valid(_devs.legacy) && !_devs.legacy->master.reserved.serial) {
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

namespace syle {

    bool vm::handle_pio_exit(uint64_t generation, uint32_t cpu_id, uint64_t rip, uint64_t qualification,
                             uint32_t insn_len, uint8_t cpl, uint32_t exit_reason, uint64_t &rax, uint64_t rdx,
                             uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                             bool (*commit_rip)(void *, uint64_t)) noexcept {
        if (!commit_rip || !acquire_runtime(generation))
            return false;
        auto *dev = devices();
        const vm_devices::pio_exit ex{rip, qualification, insn_len, cpl, exit_reason};
        const bool ok = dev && dev->handle_pio(ex, rax, rdx, vm_now_ticks, guest_rflags, rip_ctx, commit_rip, cpu_id) ==
                                   vm_devices::io_tx_status::committed;
        release_runtime();
        return ok;
    }

    bool vm::handle_mmio_exit(uint64_t generation, uint32_t cpu_id, uint64_t gpa, unsigned width, bool write,
                              uint64_t &value, uint64_t vm_now_100ns, void *commit_ctx,
                              bool (*commit_insn)(void *, uint64_t)) noexcept {
        if (!commit_insn || !acquire_runtime(generation))
            return false;
        auto *dev = devices();
        const bool ok = dev && dev->handle_mmio(gpa, width, write, value, vm_now_100ns, commit_ctx, commit_insn, cpu_id) ==
                                   vm_devices::io_tx_status::committed;
        release_runtime();
        return ok;
    }

}  // namespace syle
