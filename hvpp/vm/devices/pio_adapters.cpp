#include "../../hv/abi/hw_field.h"
#include "pio_adapters.h"

#include "pio_retire.hpp"

extern "C" {
    #include "uart/runtime_internal.h"
}

using namespace syle::vm_devices;

namespace {

    inline bool lpd_idle(const lpd_domain *d) noexcept {
        return lpd_valid(d) && !d->master.reserved.serial;
    }

    template <typename AccessFn>
    bool lpd_retire(lpd_domain *d, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, bool allow_immediate,
                    void *ctx, bool (*w)(void *, uint32_t, uint64_t), AccessFn &&access_fn) noexcept {
        if (!lpd_idle(d) || !g || !w)
            return false;
        bool dummy_failed = false;
        const pio_exit ex{rip, q, len, 0, 30};
        const auto st = retire_pio_byte(
            *d, dummy_failed, g[0], g[3], ex, allow_immediate,
            [&](lpd_domain &next, const pio_decoded &req, uint8_t &val) {
                lpd_bind(&next);
                return access_fn(next, req, val);
            },
            [&](uint64_t next_rip) {
                return w(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), next_rip);
            });
        if (st != io_tx_status::committed)
            return false;
        lpd_bind(d);
        return true;
    }

}  // namespace

extern "C" {

    bool lpd_ports(struct lpd_domain *d, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                   void *x, bool (*w)(void *, uint32_t, uint64_t)) {
        return lpd_retire(d, g, rip, q, len, true, x, w, [flags](lpd_domain &n, const pio_decoded &req, uint8_t &val) {
            return lpd_pic_access(&n, req.port, req.write, &val, flags);
        });
    }

    bool lpd_pit_io(struct lpd_domain *d, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, uint64_t tick,
                    void *x, bool (*w)(void *, uint32_t, uint64_t)) {
        return lpd_retire(d, g, rip, q, len, true, x, w, [tick](lpd_domain &n, const pio_decoded &req, uint8_t &val) {
            return lpd_pit_access(&n, tick, req.port, req.write, &val);
        });
    }

    bool lpd_uart_io(struct lpd_domain *d, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, void *x,
                     bool (*w)(void *, uint32_t, uint64_t)) {
        return lpd_retire(d, g, rip, q, len, false, x, w, [](lpd_domain &n, const pio_decoded &req, uint8_t &val) {
            return lpd_uart_access(&n, req.port, req.write, &val);
        });
    }

    bool lpic_io_flags(struct lpic_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, uint64_t q,
                       unsigned length, uint64_t flags, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
        if (!s || s->failed)
            return false;
        if (!g || !write || reason != 30 || !lpic_entry_ok(s, flags)) {
            s->failed = true;
            return false;
        }
        const pio_exit ex{rip, q, length, cpl, static_cast<uint32_t>(reason)};
        const auto st = retire_pio_byte(
            *s, s->failed, g[0], g[3], ex, true,
            [flags](lpic_state &next, const pio_decoded &req, uint8_t &val) {
                return lpic_access(&next, req.port, req.write, &val, flags);
            },
            [&](uint64_t next_rip) {
                return write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), next_rip);
            });
        if (st != io_tx_status::committed) {
            s->failed = true;
            return false;
        }
        return true;
    }

    bool lpic_io(struct lpic_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, uint64_t q,
                 unsigned len, void *ctx, bool (*w)(void *, uint32_t, uint64_t)) {
        return lpic_io_flags(s, g, rip, cpl, reason, q, len, 1u << 9, ctx, w);
    }

    enum lpit_result lpit2_io(struct lpit2 *p, uint64_t g[15], uint64_t rip, unsigned cpl, uint32_t reason, uint64_t q,
                              unsigned len, uint64_t tick, void *c, bool (*w)(void *, uint32_t, uint64_t)) {
        if (!p || !g || !w)
            return LPIT_REJECTED;
        const pio_exit ex{rip, q, len, cpl, reason};
        const auto st = retire_pio_byte(
            *p, p->failed, g[0], g[3], ex, true,
            [tick](lpit2 &next, const pio_decoded &req, uint8_t &val) {
                return lpit2_access(&next, req.port, req.write, &val, tick);
            },
            [&](uint64_t next_rip) {
                return w(c, syle_hw_field_id(SYLE_HW_GUEST_RIP), next_rip);
            });
        return st == io_tx_status::committed ? LPIT_COMMITTED : st == io_tx_status::fatal ? LPIT_FATAL : LPIT_REJECTED;
    }

    enum lpit_result lpit2_rdtsc(struct lpit2 *p, uint64_t g[15], uint64_t rip, unsigned cpl, uint32_t reason,
                                 unsigned len, uint64_t tick, void *c, bool (*w)(void *, uint32_t, uint64_t)) {
        if (!p || !g || !w || p->failed || (cpl != 0 && cpl != 3) || reason != 16 || len != 2 ||
            tick > UINT64_MAX / 1000 || !valid_rip_span(rip, len)) {
            return LPIT_REJECTED;
        }
        struct lpit2 next = *p;
        if (!lpit2_advance(&next, tick))
            return LPIT_REJECTED;
        if (!w(c, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + 2)) {
            p->failed = true;
            return LPIT_FATAL;
        }
        *p = next;
        const uint64_t tsc = tick * 1000;
        g[0] = static_cast<uint32_t>(tsc);
        g[3] = static_cast<uint32_t>(tsc >> 32);
        return LPIT_COMMITTED;
    }

    bool lumio_apply(struct linux_uart *u, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, uint64_t q,
                     unsigned len, void *ctx, bool (*write)(void *, uint32_t, uint64_t), bool *irq) {
        if (!u || !g || !write || !irq || reason != 30)
            return false;
        bool dummy_failed = false;
        bool level = false;
        const pio_exit ex{rip, q, len, cpl, static_cast<uint32_t>(reason)};
        const auto st = retire_pio_byte(
            *u, dummy_failed, g[0], g[3], ex, false,
            [&level](linux_uart &next, const pio_decoded &req, uint8_t &val) {
                if (req.port < 0x3f8 || req.port > 0x3ff)
                    return false;
                if (!linux_uart_access(&next, req.port - 0x3f8, req.write, &val))
                    return false;
                level = linux_uart_irq_level(&next);
                return true;
            },
            [&](uint64_t next_rip) {
                return write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), next_rip);
            });
        if (st != io_tx_status::committed)
            return false;
        *irq = level;
        return true;
    }

    enum lurt_result lurt_guest_io(struct linux_uart_runtime *c, uint64_t g[15], uint64_t rip, unsigned cpl,
                                   uint64_t reason, uint64_t q, unsigned len, void *x,
                                   bool (*write)(void *, uint32_t, uint64_t)) {
        if (!lurt_begin(c))
            return LURT_REJECTED;
        bool irq = false;
        if (!lumio_apply(&c->uart, g, rip, cpl, reason, q, len, x, write, &irq))
            return lurt_reject(c);
        return lurt_sync(c);
    }

}  // extern "C"
