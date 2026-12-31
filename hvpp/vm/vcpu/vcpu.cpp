#include "vcpu.hpp"
#include "../vclock.hpp"

#include "../bus.hpp"
#include "../irq/virq.hpp"

namespace syle {

    namespace {
        /* Pure 64-bit overflow-safe TSC-ticks -> virtual ns conversion (zero __udivti3). */
        uint64_t tsc_ticks_to_ns(uint64_t tsc, uint64_t tsc_khz) noexcept {
            const uint64_t mhz = (tsc_khz >= 1000u) ? (tsc_khz / 1000u) : 1000u;
            const uint64_t q = tsc / mhz;
            const uint64_t r = tsc % mhz;
            if (q > UINT64_MAX / 1000u)
                return UINT64_MAX;
            const uint64_t hi = q * 1000u;
            const uint64_t lo = (r * 1000u) / mhz;
            return (lo > UINT64_MAX - hi) ? UINT64_MAX : (hi + lo);
        }

        /* Decode x2APIC TDCR (divide configuration register) to divider {1,2,4,8,16,32,64,128}. */
        uint64_t apic_dcr_divider(uint32_t dcr) noexcept {
            const uint32_t enc = ((dcr & 0x8u) >> 1) | (dcr & 0x3u);
            static constexpr uint64_t kDiv[8] = {2u, 4u, 8u, 16u, 32u, 64u, 128u, 1u};
            return kDiv[enc & 7u];
        }

        /* Convert APIC timer count (1 GHz nominal APIC bus = 1 ns/tick * divider) to ns, saturating. */
        uint64_t apic_ticks_to_ns(uint64_t ticks, uint32_t dcr) noexcept {
            const uint64_t div = apic_dcr_divider(dcr);
            if (ticks > UINT64_MAX / div)
                return UINT64_MAX;
            return ticks * div;
        }

        uint64_t *gpr_slot(hv_gprs &r, unsigned idx) noexcept {
            switch (idx & 15u) {
                case 0u: return &r.rax;
                case 1u: return &r.rcx;
                case 2u: return &r.rdx;
                case 3u: return &r.rbx;
                case 4u: return &r.rsp;
                case 5u: return &r.rbp;
                case 6u: return &r.rsi;
                case 7u: return &r.rdi;
                case 8u: return &r.r8;
                case 9u: return &r.r9;
                case 10u: return &r.r10;
                case 11u: return &r.r11;
                case 12u: return &r.r12;
                case 13u: return &r.r13;
                case 14u: return &r.r14;
                default: return &r.r15;
            }
        }

        uint64_t gpr_read(hv_gprs &r, unsigned idx, uint8_t width, bool has_rex) noexcept {
            if (width == 1u && !has_rex && idx >= 4u && idx <= 7u)
                return (*gpr_slot(r, idx - 4u) >> 8) & UINT64_C(0xff);
            const uint64_t raw = *gpr_slot(r, idx);
            if (width == 1u) return raw & UINT64_C(0xff);
            if (width == 2u) return raw & UINT64_C(0xffff);
            if (width == 4u) return raw & UINT64_C(0xffffffff);
            return raw;
        }

        void gpr_write(hv_gprs &r, unsigned idx, uint8_t width, bool has_rex, uint64_t val) noexcept {
            if (width == 1u && !has_rex && idx >= 4u && idx <= 7u) {
                uint64_t *slot = gpr_slot(r, idx - 4u);
                *slot = (*slot & ~UINT64_C(0xff00)) | ((val & UINT64_C(0xff)) << 8);
                return;
            }
            uint64_t *slot = gpr_slot(r, idx);
            if (width == 1u)
                *slot = (*slot & ~UINT64_C(0xff)) | (val & UINT64_C(0xff));
            else if (width == 2u)
                *slot = (*slot & ~UINT64_C(0xffff)) | (val & UINT64_C(0xffff));
            else if (width == 4u)
                *slot = val & UINT64_C(0xffffffff);
            else
                *slot = val;
        }

        bool advance_modrm_len(const uint8_t *code, size_t code_len, size_t &pos, bool addr_16,
                               uint8_t &out_mod, uint8_t &out_reg_low, uint8_t &out_rm_low) noexcept {
            if (pos >= code_len)
                return false;
            const uint8_t modrm = code[pos++];
            out_mod = static_cast<uint8_t>((modrm >> 6) & 3u);
            out_reg_low = static_cast<uint8_t>((modrm >> 3) & 7u);
            out_rm_low = static_cast<uint8_t>(modrm & 7u);
            if (out_mod == 3u)
                return false;
            if (addr_16) {
                if ((out_mod == 0u && out_rm_low == 6u) || out_mod == 2u)
                    pos += 2u;
                else if (out_mod == 1u)
                    pos += 1u;
                return pos <= code_len;
            }
            if (out_rm_low == 4u) {
                if (pos >= code_len)
                    return false;
                const uint8_t sib = code[pos++];
                if (out_mod == 0u && (sib & 7u) == 5u)
                    pos += 4u;
            } else if (out_mod == 0u && out_rm_low == 5u) {
                pos += 4u;
            }
            if (out_mod == 1u)
                pos += 1u;
            else if (out_mod == 2u)
                pos += 4u;
            return pos <= code_len;
        }

        enum class mmio_tx_status : uint8_t {
            committed = 0,
            rejected = 1,
            fatal = 2,
        };

        constexpr bool can_advance_rip(uint64_t rip, uint64_t delta) noexcept {
            return delta <= UINT64_MAX - rip;
        }

        bool validate_write_span(const vcpu::write_span &span, uint8_t width) noexcept {
            if (span.count == 0u || span.count > 2u)
                return false;
            size_t total_len = 0u;
            for (size_t s_idx = 0u; s_idx < span.count; ++s_idx) {
                if (!span.ptr[s_idx] || span.len[s_idx] == 0u || span.len[s_idx] > width - total_len)
                    return false;
                total_len += span.len[s_idx];
            }
            return total_len == width;
        }

        void write_span_bytes(const vcpu::write_span &span, uint64_t val) noexcept {
            const uint8_t bytes[8] = {
                static_cast<uint8_t>(val & 0xffu),
                static_cast<uint8_t>((val >> 8u) & 0xffu),
                static_cast<uint8_t>((val >> 16u) & 0xffu),
                static_cast<uint8_t>((val >> 24u) & 0xffu),
                static_cast<uint8_t>((val >> 32u) & 0xffu),
                static_cast<uint8_t>((val >> 40u) & 0xffu),
                static_cast<uint8_t>((val >> 48u) & 0xffu),
                static_cast<uint8_t>((val >> 56u) & 0xffu),
            };
            size_t off = 0u;
            for (size_t s_idx = 0u; s_idx < span.count; ++s_idx) {
                for (size_t b = 0u; b < span.len[s_idx]; ++b)
                    span.ptr[s_idx][b] = bytes[off++];
            }
        }

        mmio_tx_status dispatch_mmio_exit(vp &hw, bus &dev_bus, vcpu &self, const virq &irq_ctrl,
                                          const vcpu::ipi_sink &ipi, vlapic *apic, vtimer &timer, uint64_t now_ns,
                                          const vcpu::guest_mem_sink &mem, const hv_exit &ex) noexcept {
            if (ex.reason == exit_reason::ept_npt_violation && (ex.qual & 4u) != 0u && (ex.qual & 3u) == 0u)
                return mmio_tx_status::rejected;
            if (!mem.read_gva)
                return mmio_tx_status::rejected;
            hv_gprs regs{};
            hv_sregs sregs{};
            if (hw.get_regs(regs) != hv_status::ok || hw.get_sregs(sregs) != hv_status::ok)
                return mmio_tx_status::rejected;
            const bool long_64 = (sregs.efer & 0x400u) != 0u && (sregs.cs.attr & 0x2000u) != 0u;
            const uint64_t rip_gva = long_64 ? regs.rip : (sregs.cs.base + (regs.rip & UINT64_C(0xffffffff)));
            uint8_t code[15]{};
            size_t code_len = 0u;
            const uint64_t avail_to_top = UINT64_MAX - rip_gva;
            const size_t max_fetch = (avail_to_top >= 14u) ? 15u : static_cast<size_t>(avail_to_top + 1u);
            for (size_t n = max_fetch; n >= 1u; --n) {
                if (mem.read_gva(mem.ctx, rip_gva, code, n, sregs)) {
                    code_len = n;
                    break;
                }
            }
            if (code_len == 0u)
                return mmio_tx_status::rejected;

            size_t pos = 0u;
            bool op16 = false;
            bool addr32 = false;
            bool rep = false;
            uint8_t seg_ovr = 0u; /* 0=default(DS), 1=ES, 2=CS, 3=SS, 4=FS, 5=GS */
            while (pos < code_len) {
                const uint8_t b = code[pos];
                if (b == 0x66u) {
                    op16 = true;
                    ++pos;
                } else if (b == 0x67u) {
                    addr32 = true;
                    ++pos;
                } else if (b == 0xf3u) {
                    rep = true;
                    ++pos;
                } else if (b == 0x26u) {
                    seg_ovr = 1u;
                    ++pos;
                } else if (b == 0x2eu) {
                    seg_ovr = 2u;
                    ++pos;
                } else if (b == 0x36u) {
                    seg_ovr = 3u;
                    ++pos;
                } else if (b == 0x3eu) {
                    seg_ovr = 0u;
                    ++pos;
                } else if (b == 0x64u) {
                    seg_ovr = 4u;
                    ++pos;
                } else if (b == 0x65u) {
                    seg_ovr = 5u;
                    ++pos;
                } else if (b == 0xf2u || b == 0xf0u) {
                    ++pos;
                } else {
                    break;
                }
            }
            bool has_rex = false;
            bool rex_w = false;
            bool rex_r = false;
            if (long_64 && pos < code_len && (code[pos] & 0xf0u) == 0x40u) {
                const uint8_t rex = code[pos++];
                has_rex = true;
                rex_w = (rex & 8u) != 0u;
                rex_r = (rex & 4u) != 0u;
            }
            if (pos >= code_len)
                return mmio_tx_status::rejected;

            const bool cs_d = (sregs.cs.attr & 0x4000u) != 0u;
            const uint8_t def_w = long_64 ? (rex_w ? 8u : (op16 ? 2u : 4u)) : ((cs_d ^ op16) ? 4u : 2u);
            const uint8_t addr_bytes = long_64 ? (addr32 ? 4u : 8u) : ((cs_d ^ addr32) ? 4u : 2u);
            const bool addr_16 = (addr_bytes == 2u);
            const uint64_t addr_mask =
                (addr_bytes == 2u) ? UINT64_C(0xffff) : (addr_bytes == 4u) ? UINT64_C(0xffffffff) : UINT64_MAX;
            auto seg_base_for = [&](uint8_t seg_id) noexcept -> uint64_t {
                if (seg_id == 4u)
                    return sregs.fs.base;
                if (seg_id == 5u)
                    return sregs.gs.base;
                if (long_64)
                    return 0u;
                switch (seg_id) {
                    case 1u: return sregs.es.base;
                    case 2u: return sregs.cs.base;
                    case 3u: return sregs.ss.base;
                    default: return sregs.ds.base;
                }
            };
            auto step_addr_reg = [&](uint64_t &reg, int64_t delta) noexcept {
                const uint64_t next = static_cast<uint64_t>(static_cast<int64_t>(reg & addr_mask) + delta) & addr_mask;
                if (addr_bytes == 2u)
                    reg = (reg & ~UINT64_C(0xffff)) | next;
                else
                    reg = next;
            };
            auto dec_rep_cx = [&](bool &adv_out) noexcept -> bool {
                adv_out = true;
                if (!rep)
                    return true;
                const uint64_t cnt = regs.rcx & addr_mask;
                if (cnt == 0u)
                    return false;
                const uint64_t next = (cnt - 1u) & addr_mask;
                if (addr_bytes == 2u)
                    regs.rcx = (regs.rcx & ~UINT64_C(0xffff)) | next;
                else
                    regs.rcx = next;
                if (next != 0u)
                    adv_out = false;
                return true;
            };
            const uint8_t op = code[pos++];

            auto map_io_err = [](io_status st) noexcept -> mmio_tx_status {
                return (st == io_status::fault) ? mmio_tx_status::fatal : mmio_tx_status::rejected;
            };
            auto do_mmio = [&](uint64_t gpa, uint8_t w, bool write, uint64_t &val) noexcept -> io_status {
                const uint64_t lapic_base = self.lapic_base();
                if (apic && gpa >= lapic_base && gpa < lapic_base + UINT64_C(0x1000)) {
                    if (w != 4u || (gpa & 3u) != 0u)
                        return io_status::rejected;
                    const uint32_t off = static_cast<uint32_t>(gpa - lapic_base);
                    if (!write) {
                        if (off == vlapic::reg_timer_ccr) {
                            uint32_t ccr = 0u;
                            if (timer.armed() && timer.deadline_ns() > now_ns) {
                                uint64_t dcr_raw = 0u;
                                (void)apic->rd(vlapic::reg_timer_dcr, dcr_raw);
                                const uint64_t one_tick_ns = apic_ticks_to_ns(1u, static_cast<uint32_t>(dcr_raw));
                                const uint64_t rem_ns = timer.deadline_ns() - now_ns;
                                const uint64_t rem_ticks = one_tick_ns ? (rem_ns / one_tick_ns) : 0u;
                                ccr = (rem_ticks > UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(rem_ticks);
                            }
                            apic->set_timer_ccr(ccr);
                        }
                        return apic->rd(off, val) ? io_status::ok : io_status::rejected;
                    }
                    const uint32_t v32 = static_cast<uint32_t>(val & UINT64_C(0xffffffff));
                    if (off == vlapic::reg_eoi) {
                        apic->eoi();
                        return io_status::ok;
                    }
                    if (!apic->wr(off, v32))
                        return io_status::rejected;
                    if (off == vlapic::reg_tpr)
                        (void)hw.set_msr(0x808u, apic->tpr());
                    if (off == vlapic::reg_icr_low && ipi.send) {
                        const uint32_t dmode = (v32 >> 8) & 7u;
                        const bool logical_dest = (v32 & (1u << 11)) != 0u;
                        const uint32_t level = (v32 >> 14) & 1u;
                        const uint32_t shorthand = (v32 >> 18) & 3u;
                        const uint8_t vec = static_cast<uint8_t>(v32 & 0xffu);
                        const bool valid_mode = (dmode == 0u) || (dmode == 1u) || (dmode == 5u && level != 0u) || (dmode == 6u);
                        if (valid_mode) {
                            const auto mode = (dmode == 1u) ? hv_ipi_mode::fixed : static_cast<hv_ipi_mode>(dmode);
                            if (shorthand == 0u) {
                                const uint32_t dest = static_cast<uint32_t>((apic->icr() >> 56) & 0xffu);
                                if (logical_dest && (dmode == 0u || dmode == 1u)) {
                                    for (uint32_t t = 0u; t < virq::max_cpus && t < 8u; ++t) {
                                        if ((dest & (1u << t)) != 0u && irq_ctrl.has_cpu(t)) {
                                            (void)ipi.send(ipi.ctx, self, t, mode, vec);
                                            if (dmode == 1u)
                                                break;
                                        }
                                    }
                                } else {
                                    (void)ipi.send(ipi.ctx, self, dest, mode, vec);
                                }
                            } else if (shorthand == 1u) {
                                (void)ipi.send(ipi.ctx, self, self.id(), mode, vec);
                            } else {
                                for (uint32_t t = 0u; t < virq::max_cpus; ++t) {
                                    if (!irq_ctrl.has_cpu(t))
                                        continue;
                                    if (shorthand == 3u && t == self.id())
                                        continue;
                                    (void)ipi.send(ipi.ctx, self, t, mode, vec);
                                }
                            }
                        }
                    } else if (off == vlapic::reg_lvt_timer) {
                        timer.set_vec(static_cast<uint8_t>(v32 & 0xffu));
                        timer.set_masked((v32 & 0x10000u) != 0u);
                    } else if (off == vlapic::reg_timer_icr) {
                        if (v32 == 0u) {
                            timer.disarm();
                        } else {
                            const uint32_t lvt = apic->lvt_timer();
                            uint64_t dcr_raw = 0u;
                            (void)apic->rd(vlapic::reg_timer_dcr, dcr_raw);
                            const uint64_t delta_ns = apic_ticks_to_ns(v32, static_cast<uint32_t>(dcr_raw));
                            timer.set_vec(static_cast<uint8_t>(lvt & 0xffu));
                            timer.set_masked((lvt & 0x10000u) != 0u);
                            timer.set_now(now_ns);
                            if (((lvt >> 17) & 3u) == 1u) {
                                timer.arm_period(delta_ns);
                            } else {
                                const uint64_t dl = (delta_ns > UINT64_MAX - now_ns) ? UINT64_MAX : (now_ns + delta_ns);
                                timer.arm_once(dl);
                            }
                        }
                    }
                    return io_status::ok;
                }
                return dev_bus.mmio_tx(gpa, w, write, val);
            };
            auto commit_after_io = [&]() noexcept -> mmio_tx_status {
                return hw.set_regs(regs) == hv_status::ok ? mmio_tx_status::committed : mmio_tx_status::fatal;
            };

            if (op == 0xaau || op == 0xabu) { /* STOS (always ES:RDI/EDI/DI) */
                const uint8_t w = (op == 0xaau) ? 1u : def_w;
                bool adv = true;
                if (!dec_rep_cx(adv)) {
                    if (!can_advance_rip(regs.rip, pos))
                        return mmio_tx_status::rejected;
                    regs.rip += pos;
                    return commit_after_io();
                }
                if (adv && !can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                uint64_t val = regs.rax;
                const io_status st = do_mmio(ex.guest_phys, w, true, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                const int64_t step = (regs.rflags & 0x400u) ? -static_cast<int64_t>(w) : static_cast<int64_t>(w);
                step_addr_reg(regs.rdi, step);
                if (adv)
                    regs.rip += pos;
                return commit_after_io();
            }
            if (op == 0xa4u || op == 0xa5u) { /* MOVS (<seg>:RSI -> ES:RDI) */
                const uint8_t w = (op == 0xa4u) ? 1u : def_w;
                bool adv = true;
                if (!dec_rep_cx(adv)) {
                    if (!can_advance_rip(regs.rip, pos))
                        return mmio_tx_status::rejected;
                    regs.rip += pos;
                    return commit_after_io();
                }
                if (adv && !can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                const bool is_write = (ex.qual & 2u) != 0u;
                const uint64_t src_gva = seg_base_for(seg_ovr) + (regs.rsi & addr_mask);
                const uint64_t dst_gva = seg_base_for(1u) + (regs.rdi & addr_mask);
                uint64_t val = 0u;
                if (is_write) {
                    if (!mem.read_gva(mem.ctx, src_gva, &val, w, sregs))
                        return mmio_tx_status::rejected;
                    const io_status st = do_mmio(ex.guest_phys, w, true, val);
                    if (st != io_status::ok)
                        return map_io_err(st);
                } else if (mem.prepare_write_gva) {
                    vcpu::write_span dst_span{};
                    if (!mem.prepare_write_gva(mem.ctx, dst_gva, w, sregs, dst_span) ||
                        !validate_write_span(dst_span, w))
                        return mmio_tx_status::rejected;
                    const io_status st = do_mmio(ex.guest_phys, w, false, val);
                    if (st != io_status::ok)
                        return map_io_err(st);
                    write_span_bytes(dst_span, val);
                } else {
                    if (!mem.write_gva)
                        return mmio_tx_status::rejected;
                    const io_status st = do_mmio(ex.guest_phys, w, false, val);
                    if (st != io_status::ok)
                        return map_io_err(st);
                    if (!mem.write_gva(mem.ctx, dst_gva, &val, w, sregs))
                        return mmio_tx_status::fatal;
                }
                const int64_t step = (regs.rflags & 0x400u) ? -static_cast<int64_t>(w) : static_cast<int64_t>(w);
                step_addr_reg(regs.rsi, step);
                step_addr_reg(regs.rdi, step);
                if (adv)
                    regs.rip += pos;
                return commit_after_io();
            }

            uint8_t op2 = 0u;
            if (op == 0x0fu) {
                if (pos >= code_len)
                    return mmio_tx_status::rejected;
                op2 = code[pos++];
            }

            uint8_t mod = 0u, reg_low = 0u, rm_low = 0u;
            if (!advance_modrm_len(code, code_len, pos, addr_16, mod, reg_low, rm_low))
                return mmio_tx_status::rejected;
            const unsigned reg = static_cast<unsigned>(reg_low) | (rex_r ? 8u : 0u);

            if (op == 0x88u || op == 0x89u) {
                if (!can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                const uint8_t w = (op == 0x88u) ? 1u : def_w;
                uint64_t val = gpr_read(regs, reg, w, has_rex);
                const io_status st = do_mmio(ex.guest_phys, w, true, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                regs.rip += pos;
                return commit_after_io();
            }
            if (op == 0x8au || op == 0x8bu) {
                if (!can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                const uint8_t w = (op == 0x8au) ? 1u : def_w;
                uint64_t val = 0u;
                const io_status st = do_mmio(ex.guest_phys, w, false, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                gpr_write(regs, reg, w, has_rex, val);
                regs.rip += pos;
                return commit_after_io();
            }
            if ((op == 0xc6u || op == 0xc7u) && reg_low == 0u) {
                const uint8_t w = (op == 0xc6u) ? 1u : def_w;
                const size_t imm_len = (w == 1u) ? 1u : (w == 2u) ? 2u : 4u;
                if (pos + imm_len > code_len)
                    return mmio_tx_status::rejected;
                uint64_t val = 0u;
                for (size_t i = 0u; i < imm_len; ++i)
                    val |= static_cast<uint64_t>(code[pos + i]) << (i * 8u);
                if (w == 8u && (val & UINT64_C(0x80000000)) != 0u)
                    val |= UINT64_C(0xffffffff00000000);
                pos += imm_len;
                if (!can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                const io_status st = do_mmio(ex.guest_phys, w, true, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                regs.rip += pos;
                return commit_after_io();
            }
            if (op == 0x63u && rex_w) {
                if (!can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                uint64_t val = 0u;
                const io_status st = do_mmio(ex.guest_phys, 4u, false, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                val = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(val & UINT64_C(0xffffffff))));
                gpr_write(regs, reg, 8u, has_rex, val);
                regs.rip += pos;
                return commit_after_io();
            }
            if (op == 0x0fu && (op2 == 0xb6u || op2 == 0xb7u || op2 == 0xbeu || op2 == 0xbfu)) {
                if (!can_advance_rip(regs.rip, pos))
                    return mmio_tx_status::rejected;
                const uint8_t src_w = (op2 == 0xb6u || op2 == 0xbeu) ? 1u : 2u;
                uint64_t val = 0u;
                const io_status st = do_mmio(ex.guest_phys, src_w, false, val);
                if (st != io_status::ok)
                    return map_io_err(st);
                if (op2 == 0xb6u)
                    val &= UINT64_C(0xff);
                else if (op2 == 0xb7u)
                    val &= UINT64_C(0xffff);
                else if (op2 == 0xbeu)
                    val = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(val & 0xffu)));
                else
                    val = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(val & 0xffffu)));
                gpr_write(regs, reg, def_w, has_rex, val);
                regs.rip += pos;
                return commit_after_io();
            }
            return mmio_tx_status::rejected;
        }
    }  // namespace

    bool vcpu::init(uint32_t id, cpu_role role) noexcept {
        if (!_hw)
            return false;
        _id = id;
        _role = role;
        _halted = false;
        _wait_sipi = (role == cpu_role::ap);
        _sipi_vec = 0;
        __atomic_store_n(&_pending_startup, uint16_t{}, __ATOMIC_RELEASE);
        __atomic_store_n(&_exec_state, static_cast<uint8_t>(exec_state::idle), __ATOMIC_RELEASE);
        return true;
    }

    bool vcpu::rst_init() noexcept {
        _halted = false;
        _wait_sipi = (_role == cpu_role::ap);
        _sipi_vec = 0;
        __atomic_store_n(&_pending_startup, uint16_t{}, __ATOMIC_RELEASE);
        return true;
    }

    bool vcpu::sipi(uint8_t vec) noexcept {
        if (_faulted || !_wait_sipi)
            return false;
        _sipi_vec = vec;
        _wait_sipi = false;
        _halted = false;
        return true;
    }

    bool vcpu::deliver_ipi(hv_ipi_mode mode, uint8_t vector, bool deferred) noexcept {
        switch (mode) {
            case hv_ipi_mode::fixed: {
                const bool ok = _vlapic && _vlapic->inject(vector, vlapic::mode_fixed_edge);
                if (ok)
                    ++_ipi_injections;
                else
                    ++_ipi_injection_failures;
                return ok;
            }
            case hv_ipi_mode::init:
                return rst_init();
            case hv_ipi_mode::startup:
                if (!_hw || _faulted || !_wait_sipi)
                    return false;
                if (deferred) {
                    uint16_t empty{};
                    return __atomic_compare_exchange_n(&_pending_startup, &empty, uint16_t(0x100u | vector), false,
                                                       __ATOMIC_RELEASE, __ATOMIC_RELAXED);
                }
                bool rollback_failed = false;
                if (_hw->install_startup_vector(vector, rollback_failed) != hv_status::ok) {
                    if (rollback_failed)
                        mark_faulted();
                    return false;
                }
                return sipi(vector);
        }
        return false;
    }

    void vcpu::tick_timer(uint64_t now) noexcept {
        if (!_vlapic)
            return;
        uint8_t vec = 0;
        if (_timer.poll(now, vec)) {
            if (_vlapic->inject(vec, vlapic::mode_fixed_edge))
                ++_timer_injections;
            else
                ++_timer_injection_failures;
        }
    }

    /* Keep the CPU non-quiescent through synchronous device dispatch and
     * retirement. A stop request is not an acknowledgement until both finish. */
    class vcpu::execution final {
        public:
            explicit execution(vcpu &cpu) noexcept : _cpu(cpu) {
                uint8_t expected = static_cast<uint8_t>(exec_state::idle);
                _held = __atomic_compare_exchange_n(&_cpu._exec_state, &expected,
                    static_cast<uint8_t>(exec_state::running), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            }
            execution(const execution &) = delete;
            execution &operator=(const execution &) = delete;
            ~execution() noexcept {
                if (!_held)
                    return;
                uint8_t running = static_cast<uint8_t>(exec_state::running);
                if (!__atomic_compare_exchange_n(&_cpu._exec_state, &running, static_cast<uint8_t>(exec_state::idle),
                                                 false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    __atomic_store_n(&_cpu._exec_state, static_cast<uint8_t>(exec_state::stopped), __ATOMIC_RELEASE);
            }
            [[nodiscard]] explicit operator bool() const noexcept { return _held; }

        private:
            vcpu &_cpu;
            bool _held{};
    };

    hv_status vcpu::run_typed(uint32_t pcpu_id, hv_exit &out_exit) noexcept {
        execution guard(*this);
        if (!guard)
            return hv_status::busy;
        if (!_hw || _faulted)
            return hv_status::invalid_state;
        return _hw->run_on(pcpu_id, out_exit);
    }

    void vcpu::request_stop() noexcept {
        uint8_t expected = static_cast<uint8_t>(exec_state::running);
        (void)__atomic_compare_exchange_n(&_exec_state, &expected, static_cast<uint8_t>(exec_state::stopping), false,
                                          __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }

    exit_act vcpu::step_once(uint32_t pcpu_id, uint64_t now_ns, bus &dev_bus, virq &irq_ctrl, hv_exit &out_exit) noexcept {
        return step_on(pcpu_id, now_ns, dev_bus, irq_ctrl, out_exit, nullptr, nullptr);
    }

    exit_act vcpu::step_on(uint32_t pcpu_id, uint64_t now_ns, bus &dev_bus, virq &irq_ctrl,
                           hv_exit &out_exit, domain *domain, vclock *clock, const step_hooks *hooks) noexcept {
        execution guard(*this);
        if (!guard || !_hw || _hw->owner_domain() != domain || _faulted || _hw->io_pending())
            return exit_act::fault;
        // Admit the whole opted-in step before touching a timer or dequeuing
        // an interrupt. Entry borrows the same gate inside this shared scope.
        auto breakpoint_step = _hw->hold_breakpoint_step();
        if (!breakpoint_step) {
            out_exit = {};
            return exit_act::retry;
        }
        if (domain && startup_pending()) {
            const auto pending = __atomic_exchange_n(&_pending_startup, uint16_t{}, __ATOMIC_ACQ_REL);
            const auto vector = static_cast<uint8_t>(pending);
            const auto st = pending ? domain->install_startup(*_hw, pcpu_id, vector) : hv_status::busy;
            if (st == hv_status::busy) {
                __atomic_store_n(&_pending_startup, pending, __ATOMIC_RELEASE);
                return exit_act::retry;
            }
            if (st != hv_status::ok || !sipi(vector)) {
                mark_faulted();
                return exit_act::fault;
            }
        }
        if (clock && clock->started()) {
            (void)clock->now_ns(now_ns);
            set_clock_offset_ns(clock->offset_ns());
        }
        tick_timer(now_ns);
        // A fixed IRQ must not wake a CPU awaiting a startup IPI or
        // disappear from its software LAPIC while that CPU is parked.
        if (_wait_sipi)
            return exit_act::halt;
        if (irq_ctrl.has_pending(_id)) {
            hv_gprs cur_regs{};
            const bool if_open = (_hw->get_regs(cur_regs) == hv_status::ok) && ((cur_regs.rflags & UINT64_C(0x200)) != 0u);
            if (if_open) {
                uint8_t vec = 0;
                if (_vlapic) {
                    if (_vlapic->peek_irq(vec)) {
                        hv_event ev{};
                        ev.type = event_type::ext_irq;
                        ev.vector = vec;
                        const auto ist = _hw->inject_event(ev);
                        if (ist == hv_status::ok) {
                            uint8_t popped = 0;
                            (void)irq_ctrl.next_irq(_id, popped);
                            (void)_hw->request_irq_window(false);
                            _halted = false;
                        } else if (ist == hv_status::busy) {
                            _halted = false;
                        } else {
                            return exit_act::fault;
                        }
                    }
                } else if (irq_ctrl.next_irq(_id, vec)) {
                    hv_event ev{};
                    ev.type = event_type::ext_irq;
                    ev.vector = vec;
                    if (_hw->inject_event(ev) != hv_status::ok)
                        return exit_act::fault;
                    (void)_hw->request_irq_window(false);
                    _halted = false;
                }
            } else {
                (void)_hw->request_irq_window(true);
            }
        }
        if (_halted)
            return exit_act::halt;

        if (_vlapic)
            (void)_hw->set_tpr_threshold(_vlapic->tpr_threshold());
        out_exit = {};
        if (hooks && hooks->before_hw_run)
            hooks->before_hw_run(hooks->ctx);
        const auto st = domain ? domain->run(*_hw, pcpu_id, out_exit) : _hw->run_on(pcpu_id, out_exit);
        if (hooks && hooks->after_hw_run)
            hooks->after_hw_run(hooks->ctx);
        if (_vlapic) {
            uint64_t vtpr = 0u;
            if (_hw->get_msr(0x808u, vtpr) == hv_status::ok)
                _vlapic->set_tpr(static_cast<uint8_t>(vtpr & 0xffu));
        }
        // Once an IRQ was consumed or a startup committed, a late backend
        // error has the established failure semantics, never blind replay.
        if (st != hv_status::ok)
            return exit_act::fault;

        if (out_exit.reason == exit_reason::none)
            return exit_act::cont;

        if (_nested.handle_exit && _hw->nested_l2_active())
            return _nested.handle_exit(_nested.ctx, *this, out_exit);

        if (out_exit.reason == exit_reason::memory_breakpoint)
            return exit_act::memory_breakpoint; // Hand the stop to the upper caller, not the device bus.

        const auto &io = out_exit.io;
        if (io.kind == hv_io_kind::pio) {
            uint64_t value = io.value;
            bus::staged_pio tx{};
            bool staged = false;
            const auto submitted = dev_bus.pio_stage(io.port, io.width, io.write, value, tx, staged);
            const auto outcome = submitted == io_status::ok ? hv_io_outcome::ok :
                                 submitted == io_status::rejected ? hv_io_outcome::rejected : hv_io_outcome::fault;
            // M2 owns stage/publication. Completing this receipt is the sole
            // CPU commit; a clean rejection just releases the receipt.
            const auto retired = _hw->complete_io(io.id, {outcome, value});
            const bool committed = submitted == io_status::ok && retired == hv_status::ok;
            if (staged)
                dev_bus.pio_finish(tx, committed);
            if (submitted == io_status::fault || retired != hv_status::ok)
                mark_faulted();
            return committed ? exit_act::cont : exit_act::fault;
        }

        switch (out_exit.reason) {
            case exit_reason::io: {
                if (out_exit.insn_len == 0u || out_exit.insn_len > 15u)
                    return exit_act::fault;
                const uint16_t port = static_cast<uint16_t>((out_exit.qual >> 16) & 0xffffu);
                const uint8_t width = static_cast<uint8_t>((out_exit.qual & 7u) + 1u);
                if (width != 1u && width != 2u && width != 4u)
                    return exit_act::fault;
                const bool is_write = (out_exit.qual & 8u) == 0u;
                const bool is_string = (out_exit.qual & 16u) != 0u;
                const bool is_rep = (out_exit.qual & 32u) != 0u;
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                if (is_string) {
                    hv_sregs sregs{};
                    if (_hw->get_sregs(sregs) != hv_status::ok)
                        return exit_act::fault;
                    const bool long_mode = (sregs.efer & (UINT64_C(1) << 10)) != 0u;
                    const bool cs_l = (sregs.cs.attr & (UINT32_C(1) << 13)) != 0u;
                    const bool cs_db = (sregs.cs.attr & (UINT32_C(1) << 14)) != 0u;
                    unsigned addr_bits = (long_mode && cs_l) ? 64u : (cs_db ? 32u : 16u);
                    const bool has_info =
                        ((out_exit.valid_fields & kHvExitValidInsnInfo) != 0u) || (out_exit.insn_info != 0u);
                    if (has_info) {
                        const uint32_t asz = (out_exit.insn_info >> 7) & 7u;
                        if (asz == 0u)
                            addr_bits = 16u;
                        else if (asz == 1u)
                            addr_bits = 32u;
                        else if (asz == 2u)
                            addr_bits = 64u;
                        else
                            return exit_act::fault;
                    }
                    const uint64_t addr_mask = (addr_bits == 64u)
                                                   ? UINT64_MAX
                                                   : ((addr_bits == 32u) ? UINT64_C(0xffffffff) : UINT64_C(0xffff));
                    uint64_t count = is_rep ? (regs.rcx & addr_mask) : UINT64_C(1);
                    if (count > UINT64_C(65536))
                        return exit_act::fault;
                    if (count != 0u) {
                        if (is_write && !_guest_mem.read_gva)
                            return exit_act::fault;
                        if (!is_write && !_guest_mem.prepare_write_gva)
                            return exit_act::fault;
                        const bool df = (regs.rflags & (UINT64_C(1) << 10)) != 0u;
                        uint64_t seg_base = (addr_bits == 64u) ? 0u : (is_write ? sregs.ds.base : sregs.es.base);
                        if (is_write && has_info) {
                            const uint32_t sreg = (out_exit.insn_info >> 15) & 7u;
                            if (sreg > 5u)
                                return exit_act::fault;
                            if (addr_bits != 64u) {
                                switch (sreg) {
                                    case 0u: seg_base = sregs.es.base; break;
                                    case 1u: seg_base = sregs.cs.base; break;
                                    case 2u: seg_base = sregs.ss.base; break;
                                    case 3u: seg_base = sregs.ds.base; break;
                                    case 4u: seg_base = sregs.fs.base; break;
                                    case 5u: seg_base = sregs.gs.base; break;
                                    default: return exit_act::fault;
                                }
                            } else if (sreg == 4u) {
                                seg_base = sregs.fs.base;
                            } else if (sreg == 5u) {
                                seg_base = sregs.gs.base;
                            }
                        }
                        const uint64_t ptr = (is_write ? regs.rsi : regs.rdi) & addr_mask;
                        const uint64_t gva = seg_base + ptr;
                        if ((out_exit.valid_fields & kHvExitValidGuestLinear) != 0u &&
                            gva != out_exit.guest_linear)
                            return exit_act::fault;
                        const hv_gprs saved_regs = regs;
                        const uint64_t next_ptr = (df ? (ptr - width) : (ptr + width)) & addr_mask;
                        if (is_write)
                            regs.rsi = (regs.rsi & ~addr_mask) | next_ptr;
                        else
                            regs.rdi = (regs.rdi & ~addr_mask) | next_ptr;
                        if (is_rep)
                            regs.rcx = (regs.rcx & ~addr_mask) | ((regs.rcx - 1u) & addr_mask);
                        if (!is_rep || (regs.rcx & addr_mask) == 0u) {
                            if (!can_advance_rip(regs.rip, out_exit.insn_len))
                                return exit_act::fault;
                            regs.rip += out_exit.insn_len;
                        }
                        uint64_t val = 0u;
                        if (is_write) {
                            if (!_guest_mem.read_gva(_guest_mem.ctx, gva, &val, width, sregs))
                                return exit_act::fault;
                            if (_hw->set_regs(regs) != hv_status::ok) {
                                mark_faulted();
                                return exit_act::fault;
                            }
                            const io_status st = dev_bus.pio_tx(port, width, true, val);
                            if (st == io_status::rejected) {
                                if (_hw->set_regs(saved_regs) != hv_status::ok)
                                    mark_faulted();
                                return exit_act::fault;
                            }
                            if (st == io_status::fault) {
                                mark_faulted();
                                return exit_act::fault;
                            }
                            return exit_act::cont;
                        }
                        if (!_guest_mem.prepare_write_gva)
                            return exit_act::fault;
                        write_span span{};
                        if (!_guest_mem.prepare_write_gva(_guest_mem.ctx, gva, width, sregs, span) ||
                            !validate_write_span(span, width))
                            return exit_act::fault;
                        if (_hw->set_regs(regs) != hv_status::ok) {
                            mark_faulted();
                            return exit_act::fault;
                        }
                        const io_status st = dev_bus.pio_tx(port, width, false, val);
                        if (st == io_status::rejected) {
                            if (_hw->set_regs(saved_regs) != hv_status::ok)
                                mark_faulted();
                            return exit_act::fault;
                        }
                        if (st == io_status::fault) {
                            mark_faulted();
                            return exit_act::fault;
                        }
                        write_span_bytes(span, val);
                        return exit_act::cont;
                    }
                    if (!can_advance_rip(regs.rip, out_exit.insn_len))
                        return exit_act::fault;
                    regs.rip += out_exit.insn_len;
                    if (_hw->set_regs(regs) != hv_status::ok) {
                        mark_faulted();
                        return exit_act::fault;
                    }
                    return exit_act::cont;
                }
                if (!can_advance_rip(regs.rip, out_exit.insn_len))
                    return exit_act::fault;
                uint64_t val = regs.rax;
                bus::staged_pio staged_tx{};
                bool used_staging = false;
                const io_status st = dev_bus.pio_stage(port, width, is_write, val, staged_tx, used_staging);
                if (st == io_status::rejected)
                    return exit_act::fault;
                if (st == io_status::fault) {
                    mark_faulted();
                    return exit_act::fault;
                }
                if (!is_write) {
                    if (width == 1u)
                        regs.rax = (regs.rax & ~UINT64_C(0xff)) | (val & 0xffu);
                    else if (width == 2u)
                        regs.rax = (regs.rax & ~UINT64_C(0xffff)) | (val & 0xffffu);
                    else
                        regs.rax = val & UINT64_C(0xffffffff);
                }
                regs.rip += out_exit.insn_len;
                if (_hw->set_regs(regs) != hv_status::ok) {
                    if (used_staging)
                        dev_bus.pio_finish(staged_tx, false);
                    mark_faulted();
                    return exit_act::fault;
                }
                if (used_staging)
                    dev_bus.pio_finish(staged_tx, true);
                return exit_act::cont;
            }
            case exit_reason::hlt: {
                _halted = true;
                hv_gprs regs{};
                if (_hw->get_regs(regs) == hv_status::ok) {
                    regs.rip += out_exit.insn_len;
                    (void)_hw->set_regs(regs);
                }
                return exit_act::halt;
            }
            case exit_reason::irq_window:
                (void)_hw->request_irq_window(false);
                return exit_act::cont;
            case exit_reason::tpr_below_threshold:
            case exit_reason::preemption_timer:
                return exit_act::cont;
            case exit_reason::machine_check:
                mark_faulted();
                return exit_act::fault;
            case exit_reason::apic_access:
            case exit_reason::virtualized_eoi:
                return exit_act::fault;
            case exit_reason::pause: {
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                const uint32_t len = out_exit.insn_len ? out_exit.insn_len : 2u;
                if (!can_advance_rip(regs.rip, len))
                    return exit_act::fault;
                regs.rip += len;
                return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
            }
            case exit_reason::cpuid: {
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                const uint32_t leaf = static_cast<uint32_t>(regs.rax);
                const uint32_t sub = static_cast<uint32_t>(regs.rcx);
                uint32_t a = 0, b = 0, c = 0, d = 0;
                switch (leaf) {
                    case 0u:
                        a = 0x15u;
                        b = 0x756e6547u; /* "Genu" */
                        d = 0x49656e69u; /* "ineI" */
                        c = 0x6c65746eu; /* "ntel" */
                        break;
                    case 1u:
                        a = 0x000506e3u;
                        b = ((_id & 0xffu) << 24) | (uint32_t(_logical_count) << 16) | (8u << 8);
                        /* The firmware binds the backend capability hook only
                         * after successfully installing nested execution. */
                        c = (1u << 0) | (1u << 9) | (1u << 13) | (1u << 19) | (1u << 20) |
                            (1u << 23) | (1u << 31);
                        if (nested_backed())
                            c |= (1u << 5); /* VMX */
                        d = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7) |
                            (1u << 8) | (1u << 9) | (1u << 11) | (1u << 12) | (1u << 13) | (1u << 14) |
                            (1u << 15) | (1u << 16) | (1u << 17) | (1u << 19) | (1u << 23) | (1u << 24) |
                            (1u << 25) | (1u << 26) | (1u << 28);
                        break;
                    case 7u:
                        if (sub == 0u)
                            b = (1u << 1); /* IA32_TSC_ADJUST */
                        break;
                    case 0x15u: {
                        // Linux also uses the crystal to program the LAPIC.
                        // Match apic_ticks_to_ns() and the whole-MHz TSC clock.
                        const auto mhz = static_cast<uint32_t>(_tsc_khz / 1000u);
                        uint32_t x = 1000u, y = mhz;
                        while (y) {
                            const auto r = x % y;
                            x = y;
                            y = r;
                        }
                        // Leave the leaf unavailable if crystal_kHz * numerator
                        // cannot be evaluated in a 32-bit guest intermediate.
                        if (mhz && mhz / x <= UINT32_MAX / 1000000u) {
                            a = 1000u / x;
                            b = mhz / x;
                            c = 1000000000u;
                        }
                        break;
                    }
                    case 0x40000000u:
                        a = 0x40000000u;
                        b = 0x656c7953u; /* "Syle" */
                        c = 0x00005648u; /* "HV\0\0" */
                        d = 0u;
                        break;
                    case 0x80000000u:
                        a = 0x80000008u;
                        break;
                    case 0x80000001u:
                        c = (1u << 0) | (1u << 8); /* LAHF_LM | PREFETCHW */
                        d = (1u << 11) | (1u << 20) | (1u << 29); /* SYSCALL | NX | LM */
                        break;
                    case 0x80000007u:
                        d = (1u << 8); /* Invariant TSC */
                        break;
                    case 0x80000008u:
                        a = 36u | (48u << 8); /* 36-bit physical / 48-bit virtual */
                        break;
                    default:
                        break;
                }
                regs.rax = a;
                regs.rbx = b;
                regs.rcx = c;
                regs.rdx = d;
                regs.rip += out_exit.insn_len ? out_exit.insn_len : 2u;
                return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
            }
            case exit_reason::msr_read: {
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                const uint32_t msr = static_cast<uint32_t>(regs.rcx);
                uint64_t val = 0;
                if (msr == 0x1bu) {
                    val = _msr_apic_base ? _msr_apic_base
                                         : (UINT64_C(0xfee00800) | (_role == cpu_role::bsp ? UINT64_C(0x100) : 0u));
                } else if (msr == 0x3bu) {
                    val = _msr_tsc_adjust;
                } else if (msr == 0xfeu) {
                    val = 0x508u; /* IA32_MTRRCAP: 8 variable + fixed + WC */
                } else if (msr == 0x179u) {
                    val = 4u; /* IA32_MCG_CAP: 4 banks */
                } else if (msr == 0x17au) {
                    val = _msr_mcg_status;
                } else if (msr == 0x1a0u) {
                    val = 0x1801u; /* IA32_MISC_ENABLE: fast strings, no PEBS/BTS */
                } else if (msr >= 0x200u && msr <= 0x20fu) {
                    val = _msr_mtrr_var[msr - 0x200u];
                } else if (msr == 0x250u || msr == 0x258u || msr == 0x259u || (msr >= 0x268u && msr <= 0x26fu)) {
                    const unsigned idx = (msr == 0x250u) ? 0u : (msr < 0x260u ? (msr - 0x257u) : (msr - 0x265u));
                    val = _msr_mtrr_fix[idx];
                } else if (msr == 0x2ffu) {
                    val = _msr_mtrr_def_type ? _msr_mtrr_def_type : UINT64_C(0x0c06);
                } else if (msr >= 0x400u && msr < 0x410u) {
                    val = ((msr & 3u) == 0u) ? _msr_mc_ctl[(msr - 0x400u) / 4u] : 0u;
                } else if (msr == 0x6e0u) {
                    val = _timer.armed() ? _tsc_deadline : 0u;
                } else if (msr >= 0x800u && msr <= 0x83fu && _vlapic) {
                    const uint32_t reg = (msr - 0x800u) << 4;
                    if (msr == 0x802u)
                        val = _id;
                    else if (!_vlapic->rd(reg, val))
                        val = 0u;
                } else if (_nested.read_msr && (msr == 0x3au || (msr >= 0x480u && msr <= 0x491u))) {
                    if (!_nested.read_msr(_nested.ctx, msr, val))
                        val = 0u;
                } else {
                    if (_hw->get_msr(msr, val) != hv_status::ok)
                        val = 0u;
                }
                regs.rax = val & UINT64_C(0xffffffff);
                regs.rdx = val >> 32;
                regs.rip += out_exit.insn_len ? out_exit.insn_len : 2u;
                return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
            }
            case exit_reason::msr_write: {
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                const uint32_t msr = static_cast<uint32_t>(regs.rcx);
                const uint64_t val = (regs.rdx << 32) | (regs.rax & UINT64_C(0xffffffff));
                if (msr == 0x1bu) {
                    _msr_apic_base = (val & ~UINT64_C(0x100)) | (_role == cpu_role::bsp ? UINT64_C(0x100) : 0u);
                    (void)_hw->set_msr(msr, _msr_apic_base);
                } else if (msr == 0x3bu) {
                    _msr_tsc_adjust = val;
                } else if (msr == 0x17au) {
                    _msr_mcg_status = val;
                } else if (msr >= 0x200u && msr <= 0x20fu) {
                    _msr_mtrr_var[msr - 0x200u] = val;
                } else if (msr == 0x250u || msr == 0x258u || msr == 0x259u || (msr >= 0x268u && msr <= 0x26fu)) {
                    const unsigned idx = (msr == 0x250u) ? 0u : (msr < 0x260u ? (msr - 0x257u) : (msr - 0x265u));
                    _msr_mtrr_fix[idx] = val;
                } else if (msr == 0x2ffu) {
                    _msr_mtrr_def_type = val;
                } else if (msr >= 0x400u && msr < 0x410u) {
                    if ((msr & 3u) == 0u)
                        _msr_mc_ctl[(msr - 0x400u) / 4u] = val;
                } else if (msr == 0x6e0u) { /* IA32_TSC_DEADLINE (guest writes TSC ticks) */
                    _tsc_deadline = val;
                    if (val == 0u) {
                        _timer.disarm();
                    } else {
                        if (_vlapic) {
                            const uint32_t lvt = _vlapic->lvt_timer();
                            _timer.set_vec(static_cast<uint8_t>(lvt & 0xffu));
                            _timer.set_masked((lvt & 0x10000u) != 0u);
                        }
                        const uint64_t rel_tsc = (val > _tsc_origin) ? (val - _tsc_origin) : 0u;
                        const uint64_t host_dl_ns = tsc_ticks_to_ns(rel_tsc, _tsc_khz);
                        const uint64_t dl_ns =
                            (host_dl_ns > _clock_offset_ns) ? (host_dl_ns - _clock_offset_ns) : 0u;
                        _timer.set_now(now_ns);
                        _timer.arm_once(dl_ns < now_ns ? now_ns : dl_ns);
                    }
                } else if (msr == 0x830u) { /* X2APIC ICR (INIT / SIPI / Fixed IPI) */
                    if (_ipi.send) {
                        const uint32_t dest = static_cast<uint32_t>(val >> 32);
                        const auto mode = static_cast<hv_ipi_mode>((val >> 8) & 0x7u);
                        const uint8_t vec = static_cast<uint8_t>(val & 0xffu);
                        (void)_ipi.send(_ipi.ctx, *this, dest, mode, vec);
                    }
                } else if (msr == 0x832u && _vlapic) { /* X2APIC LVT_TIMER */
                    (void)_vlapic->wr(vlapic::reg_lvt_timer, val);
                    _timer.set_vec(static_cast<uint8_t>(val & 0xffu));
                    _timer.set_masked((val & 0x10000u) != 0u);
                } else if (msr == 0x83eu && _vlapic) { /* X2APIC TMR_DIV */
                    (void)_vlapic->wr(vlapic::reg_timer_dcr, val);
                } else if (msr == 0x838u && _vlapic) { /* X2APIC TMR_INIT (guest writes APIC counts) */
                    (void)_vlapic->wr(vlapic::reg_timer_icr, val);
                    if (val == 0u) {
                        _timer.disarm();
                    } else {
                        const uint32_t lvt = _vlapic->lvt_timer();
                        uint64_t dcr_raw = 0u;
                        (void)_vlapic->rd(vlapic::reg_timer_dcr, dcr_raw);
                        const uint32_t dcr = static_cast<uint32_t>(dcr_raw);
                        const uint64_t delta_ns = apic_ticks_to_ns(val, dcr);
                        _timer.set_vec(static_cast<uint8_t>(lvt & 0xffu));
                        _timer.set_masked((lvt & 0x10000u) != 0u);
                        _timer.set_now(now_ns);
                        if (((lvt >> 17) & 3u) == 1u) {
                            _timer.arm_period(delta_ns);
                        } else {
                            const uint64_t dl = (delta_ns > UINT64_MAX - now_ns) ? UINT64_MAX : (now_ns + delta_ns);
                            _timer.arm_once(dl);
                        }
                    }
                } else if (msr == 0x80bu && _vlapic) { /* X2APIC EOI */
                    _vlapic->eoi();
                } else if (msr >= 0x800u && msr <= 0x83fu && _vlapic) {
                    (void)_vlapic->wr((msr - 0x800u) << 4, val);
                } else {
                    (void)_hw->set_msr(msr, val);
                }
                regs.rip += out_exit.insn_len ? out_exit.insn_len : 2u;
                return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
            }
            case exit_reason::triple_fault:
                return exit_act::stop;
            case exit_reason::none:
            case exit_reason::ext_irq:
            case exit_reason::nmi_window:
                return exit_act::cont;
            case exit_reason::nested: {
                if (_nested.handle_exit)
                    return _nested.handle_exit(_nested.ctx, *this, out_exit);
                hv_gprs regs{};
                if (_hw->get_regs(regs) != hv_status::ok)
                    return exit_act::fault;
                regs.rflags = (regs.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x1); /* CF=1: VMfailInvalid */
                regs.rip += out_exit.insn_len ? out_exit.insn_len : 3u;
                return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
            }
            case exit_reason::mmio:
            case exit_reason::ept_npt_violation: {
                const mmio_tx_status st =
                    dispatch_mmio_exit(*_hw, dev_bus, *this, irq_ctrl, _ipi, _vlapic, _timer, now_ns, _guest_mem, out_exit);
                if (st == mmio_tx_status::committed)
                    return exit_act::cont;
                if (st == mmio_tx_status::fatal)
                    mark_faulted();
                return exit_act::fault;
            }
            case exit_reason::cr_access: {
                const uint32_t cr_num = static_cast<uint32_t>(out_exit.qual & 0xfu);
                const uint32_t acc = static_cast<uint32_t>((out_exit.qual >> 4) & 3u);
                const uint32_t gpr = static_cast<uint32_t>((out_exit.qual >> 8) & 0xfu);
                if (cr_num == 8u && _vlapic && (acc == 0u || acc == 1u)) {
                    hv_gprs regs{};
                    if (_hw->get_regs(regs) != hv_status::ok)
                        return exit_act::fault;
                    if (acc == 0u) {
                        const uint64_t v = *gpr_slot(regs, gpr);
                        _vlapic->set_tpr(static_cast<uint8_t>((v & 0xfu) << 4));
                    } else {
                        *gpr_slot(regs, gpr) = static_cast<uint64_t>(_vlapic->tpr() >> 4);
                    }
                    regs.rip += out_exit.insn_len ? out_exit.insn_len : 4u;
                    return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
                }
                if (cr_num == 4u && (acc == 0u || acc == 1u)) {
                    /* CR4 bit 13 (0x2000) is VMXE (CR4.PGE is bit 7 / 0x80 and is unmasked). */
                    constexpr uint64_t kCr4Vmxe = UINT64_C(1) << 13;
                    hv_gprs regs{};
                    hv_sregs sregs{};
                    if (_hw->get_regs(regs) != hv_status::ok || _hw->get_sregs(sregs) != hv_status::ok)
                        return exit_act::fault;
                    if (acc == 0u) {
                        const uint64_t val = *gpr_slot(regs, gpr);
                        if ((val & kCr4Vmxe) != 0u && !nested_backed()) {
                            hv_event gp{};
                            gp.type = event_type::hw_exception;
                            gp.vector = 13u;
                            gp.has_error_code = true;
                            gp.error_code = 0u;
                            return _hw->inject_event(gp) == hv_status::ok ? exit_act::cont : exit_act::fault;
                        }
                        sregs.cr4 = val;
                        if (_hw->set_sregs(sregs) != hv_status::ok)
                            return exit_act::fault;
                    } else {
                        *gpr_slot(regs, gpr) = nested_backed() ? sregs.cr4 : (sregs.cr4 & ~kCr4Vmxe);
                    }
                    regs.rip += out_exit.insn_len ? out_exit.insn_len : 3u;
                    return _hw->set_regs(regs) == hv_status::ok ? exit_act::cont : exit_act::fault;
                }
                return exit_act::fault;
            }
            case exit_reason::exception:
                return exit_act::fault;
            default:
                return exit_act::fault;
        }
    }

}  // namespace syle
