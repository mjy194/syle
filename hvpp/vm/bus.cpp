#include "bus_binding.hpp"
#include "devices/pt_bar_routes.hpp"
#include "devices/pt_device.hpp"

namespace {

    using syle::vm_detail::bus_binding;
    constexpr uint64_t page_mask = ~UINT64_C(4095);

    constexpr bool port_width(unsigned w) noexcept {
        return w == 1 || w == 2 || w == 4;
    }

    constexpr bool ranges_overlap(uint64_t a_base, uint64_t a_size, uint64_t b_base, uint64_t b_size) noexcept {
        if (!a_size || !b_size)
            return false;
        const uint64_t a_last = a_base + (a_size - 1u);
        const uint64_t b_last = b_base + (b_size - 1u);
        return a_base <= b_last && b_base <= a_last;
    }

    constexpr bool range_contains(uint64_t base, uint64_t size, uint64_t addr, uint64_t width) noexcept {
        if (!size || !width)
            return false;
        const uint64_t last = base + (size - 1u);
        const uint64_t req_last = addr + (width - 1u);
        return addr >= base && req_last <= last;
    }

}  // namespace

namespace syle {

    bool bus::empty() const noexcept {
        return pio_count() == 0u && mmio_count() == 0u && pci_count() == 0u && device_count() == 0u &&
               _pt_bar_leases == 0u && !_closing_all && _binding == nullptr;
    }

    bus::~bus() noexcept {
        if (!empty())
            __builtin_trap();
    }

    bool bus::register_pio(uint16_t base, uint32_t size, void *ctx, const dev_ops *ops) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit || !ops || !size || size > UINT32_C(0x10000) - base)
            return false;
        if ((ops->pio_stage != nullptr) != (ops->pio_commit != nullptr))
            return false;
        if (!ops->pio && !ops->pio_tx && !ops->pio_stage)
            return false;
        size_t free_slot = kMaxPioRanges;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active) {
                if (ranges_overlap(_pio[i].base, _pio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxPioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxPioRanges)
            return false;
        _pio[free_slot] = {base, size, true, ctx, ops};
        return true;
    }

    bool bus::unregister_pio(uint16_t base, uint32_t size, const void *ctx) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active && _pio[i].base == base && _pio[i].size == size && _pio[i].ctx == ctx) {
                _pio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_mmio(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops) noexcept {
        return register_mmio_impl(base, size, ctx, ops, false);
    }

    bool bus::register_static_mmio(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops) noexcept {
        return register_mmio_impl(base, size, ctx, ops, true);
    }

    bool bus::register_mmio_impl(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops,
                                bool static_only, const pt_bar *bar_identity) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit || !ops || (!ops->mmio && !ops->mmio_tx) || !size || base > UINT64_MAX - (size - 1u))
            return false;
        if (static_only) {
            // Require explicit lifecycle registration and a dedicated emulated
            // MMIO callback. Never adopt the implicit/passthrough adapter.
            if (!_aperture || _binding || !ctx || !ops->try_close || (!ops->mmio_tx && !ops->mmio) ||
                ops->pio || ops->pio_tx || ops->pio_stage || ops->pio_commit || ops->pci_cfg ||
                ops->tick || ops->poll_irq)
                return false;
            bool registered = false;
            for (const auto &dev : _devs)
                registered |= dev.active && dev.ctx == ctx && dev.ops == ops;
            if (!registered)
                return false;
        }
        size_t free_slot = kMaxMmioRanges;
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active) {
                if (ranges_overlap(_mmio[i].base, _mmio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxMmioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxMmioRanges)
            return false;
        _mmio[free_slot] = {base, size, true, static_only, ctx, ops, bar_identity};
        return true;
    }

    const bus::mmio_entry *bus::static_mmio_route(uint64_t gpa, uint8_t width) const noexcept {
        if (!_aperture || !_aperture->borrowed() || _binding ||
            (!port_width(width) && width != 8u) || gpa > UINT64_MAX - (width - 1u))
            return nullptr;
        for (const auto &route : _mmio)
            if (route.active && route.static_only && range_contains(route.base, route.size, gpa, width))
                return &route;
        return nullptr;
    }

    bool bus::unregister_mmio(uint64_t base, uint64_t size, const void *ctx) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active && !_mmio[i].bar_identity && _mmio[i].base == base &&
                _mmio[i].size == size && _mmio[i].ctx == ctx) {
                _mmio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_pci(uint8_t dev, void *ctx, const dev_ops *ops) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        if (dev >= kMaxPciDevs || !ops || !ops->pci_cfg || _pci[dev].active)
            return false;
        _pci[dev] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_pci(uint8_t dev, const void *ctx) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        if (dev >= kMaxPciDevs || !_pci[dev].active || _pci[dev].ctx != ctx)
            return false;
        _pci[dev] = {};
        return true;
    }

    bool bus::register_device(void *ctx, const dev_ops *ops) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        if (!ops || (!ops->tick && !ops->poll_irq && !ops->try_close))
            return false;
        size_t free_slot = kMaxDevices;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active) {
                if (_devs[i].ctx == ctx && _devs[i].ops == ops)
                    return false;
            } else if (free_slot == kMaxDevices) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxDevices)
            return false;
        _devs[free_slot] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_device(const void *ctx, const dev_ops *ops) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        for (const auto &route : _mmio)
            if (route.active && route.static_only && route.ctx == ctx && route.ops == ops)
                return false;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active && _devs[i].ctx == ctx && _devs[i].ops == ops) {
                _devs[i] = {};
                return true;
            }
        }
        return false;
    }

    size_t bus::pio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPioRanges; ++i)
            n += _pio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::mmio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxMmioRanges; ++i)
            n += _mmio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::pci_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPciDevs; ++i)
            n += _pci[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::device_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxDevices; ++i)
            n += _devs[i].active ? 1u : 0u;
        return n;
    }

    bool bus::tick_failed() const noexcept {
        return _tick_failed || (_binding && _binding->tick_failed && *_binding->tick_failed);
    }

    io_status bus::pio_stage(uint16_t port, uint8_t w, bool wr, uint64_t &val, staged_pio &out_tx,
                             bool &used_staging) noexcept {
        out_tx = {};
        used_staging = false;
        if (!port_width(w) || w > 0x10000u - port)
            return io_status::rejected;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            const auto &e = _pio[i];
            if (e.active && range_contains(e.base, e.size, port, w)) {
                uint64_t staged = val;
                if (e.ops->pio_stage && e.ops->pio_commit) {
                    uint64_t token = 0u;
                    const io_status st = e.ops->pio_stage(e.ctx, port, w, wr, staged, token);
                    if (st != io_status::ok)
                        return st;
                    val = staged;
                    out_tx = {e.ctx, e.ops->pio_commit, token, true};
                    used_staging = true;
                    return io_status::ok;
                }
                if (e.ops->pio_tx) {
                    const io_status st = e.ops->pio_tx(e.ctx, port, w, wr, staged);
                    if (st != io_status::ok)
                        return st;
                    val = staged;
                    return io_status::ok;
                }
                /* Legacy bool callback cannot distinguish pre-effect rejection from post-effect failure. */
                if (!e.ops->pio(e.ctx, port, w, wr, staged))
                    return io_status::fault;
                val = staged;
                return io_status::ok;
            }
        }
        if (!_binding || !_binding->port_access)
            return io_status::rejected;
        uint64_t staged = val;
        if (!_binding->port_access(*_binding, port, w, wr, staged))
            return io_status::fault;
        val = staged;
        return io_status::ok;
    }

    void bus::pio_finish(staged_pio &tx, bool publish) noexcept {
        if (!tx.active)
            return;
        tx.active = false;
        if (tx.commit_fn)
            tx.commit_fn(tx.ctx, tx.token, publish);
    }

    io_status bus::pio_tx(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept {
        staged_pio tx{};
        bool used_staging = false;
        const io_status st = pio_stage(port, w, wr, val, tx, used_staging);
        if (st == io_status::ok && used_staging)
            pio_finish(tx, true);
        return st;
    }

    bool bus::pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept {
        return pio_tx(port, w, wr, val) == io_status::ok;
    }

    io_status bus::mmio_tx(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept {
        if ((!port_width(w) && w != 8) || gpa > UINT64_MAX - (w - 1u))
            return io_status::rejected;
        if (_binding && _binding->claims_mmio && _binding->claims_mmio(*_binding, gpa)) {
            uint64_t staged = val;
            if (!_binding->passthrough)
                return io_status::rejected;
            if (!_binding->passthrough(*_binding, gpa, w, wr, staged))
                return io_status::fault;
            val = staged;
            return io_status::ok;
        }
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            const auto &e = _mmio[i];
            if (e.active && !e.static_only && range_contains(e.base, e.size, gpa, w)) {
                uint64_t staged = val;
                if (e.ops->mmio_tx) {
                    const io_status st = e.ops->mmio_tx(e.ctx, gpa, w, wr, staged);
                    if (st != io_status::ok)
                        return st;
                    val = staged;
                    return io_status::ok;
                }
                if (!e.ops->mmio(e.ctx, gpa, w, wr, staged))
                    return io_status::fault;
                val = staged;
                return io_status::ok;
            }
        }
        if (!_binding)
            return io_status::rejected;
        const auto &b = *_binding;
        bus_binding::access op{};
        if ((gpa & page_mask) == _platform.ioapic_base && w == 4)
            op = b.ioapic;
        else if ((gpa & page_mask) == _platform.hpet_base)
            op = b.hpet;
        if (!op)
            return io_status::rejected;
        uint64_t staged = val;
        if (!op(b, gpa, w, wr, staged))
            return io_status::fault;
        val = staged;
        return io_status::ok;
    }

    bool bus::mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept {
        return mmio_tx(gpa, w, wr, val) == io_status::ok;
    }

    bool bus::pci_cfg(uint8_t dev, uint16_t off, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (dev >= 32 || !port_width(w) || off >= 4096 || w > 4096u - off || (off & (w - 1u)))
            return false;
        if (_binding && _binding->claims_pci && _binding->claims_pci(*_binding, dev)) {
            uint64_t staged = val;
            if (!_binding->physical_cfg || !_binding->physical_cfg(*_binding, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (_pci[dev].active) {
            uint64_t staged = val;
            if (!_pci[dev].ops->pci_cfg(_pci[dev].ctx, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (!_binding || !_binding->virtual_cfg)
            return false;
        uint64_t staged = val;
        if (!_binding->virtual_cfg(*_binding, dev, off, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::poll_irq(uint8_t &vec, uint8_t &dest) noexcept {
        if (tick_failed())
            return false;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            const auto &e = _devs[i];
            if (e.active && e.ops->poll_irq) {
                uint8_t next_vec{}, next_dest{};
                if (e.ops->poll_irq(e.ctx, next_vec, next_dest)) {
                    vec = next_vec;
                    dest = next_dest;
                    return true;
                }
            }
        }
        if (!_binding || !_binding->peek_irq)
            return false;
        uint8_t next_vec{}, next_dest{};
        if (!_binding->peek_irq(*_binding, next_vec, next_dest))
            return false;
        vec = next_vec;
        dest = next_dest;
        return true;
    }

    void bus::tick(uint64_t now) noexcept {
        if (!_tick_failed) {
            for (size_t i = 0; i < kMaxDevices; ++i) {
                const auto &e = _devs[i];
                if (e.active && e.ops->tick && !e.ops->tick(e.ctx, now)) {
                    _tick_failed = true;
                    break;
                }
            }
        }
        if (_binding && _binding->advance && _binding->tick_failed && !*_binding->tick_failed)
            *_binding->tick_failed = !_binding->advance(*_binding, now);
    }

}  // namespace syle

namespace syle {

    pt_bar_routes::binding *pt_bar_routes::find(const pt_device &d) noexcept {
        if (__atomic_load_n(&d._bar_owner, __ATOMIC_ACQUIRE) != this)
            return nullptr;
        for (auto &b : _devices)
            if (b.device == &d)
                return &b;
        return nullptr;
    }

    bool pt_bar_routes::empty() const noexcept {
        for (const auto &b : _devices)
            if (b.device)
                return false;
        return true;
    }

    bool pt_bar_routes::begin(pt_device &d, void *host, const dev_ops &ops) noexcept {
        detail::aperture_edit edit(_bus._aperture);
        if (!edit || _bus._closing_all || !host || (!ops.mmio_tx && !ops.mmio))
            return false;
        binding *free = nullptr;
        for (auto &b : _devices) {
            if (b.device && b.host == host)
                return false;
            if (!b.device && !free)
                free = &b;
        }
        if (!free)
            return false;
        pt_bar_routes *unowned = nullptr;
        if (!__atomic_compare_exchange_n(&d._bar_owner, &unowned, this, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return false;

        // A fresh claim must have neither a BAR nor another bus reference to
        // the same host slot. An aborted begin never installs a lease.
        const binding fresh{&d, host, &ops, {}, true};
        if (!verify_routes(fresh, false)) {
            __atomic_store_n(&d._bar_owner, static_cast<pt_bar_routes *>(nullptr), __ATOMIC_RELEASE);
            return false;
        }
        d.clear_bars();
        *free = fresh;
        free->withdrawn = false;
        ++_bus._pt_bar_leases;
        return true;
    }

    uint64_t pt_bar_routes::proposed_base(const pt_device &d, unsigned i, uint64_t size, bool wide) noexcept {
        const auto *b = find(d);
        if (!b || b->withdrawn || i >= 6 || (wide && i == 5) || !size || (size & (size - 1u)) ||
            size > kLimit - kBase)
            return 0;
        if (d.bars[i].mmio_registered || (i && d.bars[i - 1].mmio_registered && d.bars[i - 1].wide) ||
            (wide && d.bars[i + 1].mmio_registered))
            return 0;
        const uint64_t align = size >= 4096u ? size : 4096u;
        uint64_t cand = (kBase + align - 1u) & ~(align - 1u);
        if (cand < kBase)
            return 0;
        while (cand <= kLimit && size <= kLimit - cand) {
            uint64_t conflict_end = 0;
            for (const auto &dev : _devices) {
                if (!dev.device)
                    continue;
                for (const auto &iv : dev.bars) {
                    if (!iv.size)
                        continue;
                    const uint64_t iv_end = iv.base + iv.size;
                    if (cand < iv_end && iv.base < cand + size) {
                        if (iv_end > conflict_end)
                            conflict_end = iv_end;
                    }
                }
            }
            if (!conflict_end)
                return cand;
            const uint64_t next = (conflict_end + align - 1u) & ~(align - 1u);
            if (next <= cand || next < conflict_end)
                return 0;
            cand = next;
        }
        return 0;
    }

    bool pt_bar_routes::can_place(const pt_device &d, unsigned i, uint64_t size, bool wide) noexcept {
        detail::aperture_edit edit(_bus._aperture);
        return edit && proposed_base(d, i, size, wide) != 0;
    }

    bool pt_bar_routes::expose(pt_device &d, unsigned i, uint64_t host_base,
                               uint64_t size, uint32_t flags, bool wide) noexcept {
        detail::aperture_edit edit(_bus._aperture);
        if (!edit || !host_base)
            return false;
        const uint64_t base = proposed_base(d, i, size, wide);
        if (!base)
            return false;
        auto *b = find(d);
        if (!b || !_bus.register_mmio_impl(base, size, b->host, b->ops, false, &d.bars[i]))
            return false;
        d.bars[i] = {base, host_base, size, flags, true, wide, false, false};
        b->bars[i] = {base, size};
        return true;
    }

    bool pt_bar_routes::verify_routes(const binding &b, bool detach) noexcept {
        // A context still referenced by a different bus entry is not safe to
        // release, regardless of the entry's callbacks. Do not touch it here.
        const auto references_slot = [&](const auto &entries) noexcept {
            for (const auto &r : entries)
                if (r.active && r.ctx == b.host)
                    return true;
            return false;
        };
        if (references_slot(_bus._pio) || references_slot(_bus._pci) || references_slot(_bus._devs) ||
            (_bus._binding && _bus._binding->context == b.host))
            return false;

        // Only the private tag identifies a BAR. Context and callbacks merely
        // validate that identity. This immovable descriptor can be handed over
        // only after all tags and slot references are gone.
        const auto &d = *b.device;
        bus::mmio_entry *routes[6]{};
        for (auto &r : _bus._mmio) {
            if (!r.active)
                continue;
            unsigned i = 0;
            while (i < 6u && r.bar_identity != &d.bars[i])
                ++i;
            if (i == 6u && r.ctx != b.host)
                continue;
            if (b.withdrawn || i == 6u || r.ctx != b.host || r.ops != b.ops || r.static_only || routes[i])
                return false;
            const auto &bar = d.bars[i];
            if (!bar.mmio_registered || r.base != bar.guest_base || r.size != bar.size)
                return false;
            routes[i] = &r;
        }
        for (unsigned i = 0u; i < 6u; ++i)
            if ((routes[i] != nullptr) != d.bars[i].mmio_registered)
                return false;
        if (detach)
            for (auto *r : routes)
                if (r)
                    *r = {};
        return true;
    }

    bool pt_bar_routes::withdraw(pt_device &d) noexcept {
        detail::aperture_edit edit(_bus._aperture);
        if (!edit)
            return false;
        auto *b = find(d);
        if (!b || !verify_routes(*b, true))
            return false;
        if (!b->withdrawn) {
            d.clear_bars();
            b->withdrawn = true;
        }
        return true;
    }

    bool pt_bar_routes::finish(pt_device &d, bool) noexcept {
        detail::aperture_edit edit(_bus._aperture);
        if (!edit)
            return false;
        auto *b = find(d);
        if (!b || !b->withdrawn || !_bus._pt_bar_leases || !verify_routes(*b, false))
            return false;
        *b = {};
        --_bus._pt_bar_leases;
        __atomic_store_n(&d._bar_owner, static_cast<pt_bar_routes *>(nullptr), __ATOMIC_RELEASE);
        return true;
    }

    bool bus::try_close_all() noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit || _pt_bar_leases || _closing_all)
            return false;
        _closing_all = true;
        bool all_ok = true;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (!_devs[i].active)
                continue;
            if (_devs[i].ops->try_close && !_devs[i].ops->try_close(_devs[i].ctx)) {
                all_ok = false;
                continue;
            }
            const void *const ctx = _devs[i].ctx;
            const dev_ops *const ops = _devs[i].ops;
            _devs[i] = {};
            for (size_t j = 0; j < kMaxPioRanges; ++j) {
                if (_pio[j].active && _pio[j].ctx == ctx && _pio[j].ops == ops)
                    _pio[j] = {};
            }
            for (size_t j = 0; j < kMaxMmioRanges; ++j) {
                if (_mmio[j].active && _mmio[j].ctx == ctx && _mmio[j].ops == ops)
                    _mmio[j] = {};
            }
            for (size_t j = 0; j < kMaxPciDevs; ++j) {
                if (_pci[j].active && _pci[j].ctx == ctx && _pci[j].ops == ops)
                    _pci[j] = {};
            }
        }
        if (all_ok) {
            for (size_t j = 0; j < kMaxPioRanges; ++j)
                _pio[j] = {};
            for (size_t j = 0; j < kMaxMmioRanges; ++j)
                _mmio[j] = {};
            for (size_t j = 0; j < kMaxPciDevs; ++j)
                _pci[j] = {};
        }
        _closing_all = false;
        return all_ok;
    }

    bool pt_bar_routes::reset_if_empty() noexcept {
        detail::aperture_edit edit(_bus._aperture);
        return edit && empty();
    }

}  // namespace syle
