#include "ap_native.hpp"

namespace krnl::cpu {
#ifdef SYLE_HOST_SMP
    namespace {
        enum class phase : uint32_t { idle, filling, queued, running, complete, joined, detached, parked, failed };

        struct alignas(64) mailbox {
            phase status{};
            ap_ref handle{0}; // Overwritten before publication. Keep the entire pool in .bss.
            apic local{};
            uint32_t target{};
            wake_mode wake{};
            ap_callback fn{};
            bool (*task)(void *) noexcept {};
            void *context{};
            bool result{};
            uint64_t token{};
            unsigned receipt{};
            uint64_t retired[worker_call::receipt_capacity]{};

            phase load() const noexcept {
                phase value;
                __atomic_load(&status, &value, __ATOMIC_ACQUIRE);
                return value;
            }
            void publish(phase next) noexcept { __atomic_store(&status, &next, __ATOMIC_RELEASE); }
            bool transition(phase expected, phase next) noexcept {
                return __atomic_compare_exchange(&status, &expected, &next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            }

            bool reserve_receipt(uint64_t id) noexcept {
                token = id;
                if (!id) return true;
                receipt = worker_call::receipt_capacity;
                for (unsigned i = 0; i < worker_call::receipt_capacity; ++i) {
                    const auto held = __atomic_load_n(&retired[i], __ATOMIC_ACQUIRE);
                    if (held == id) return false;
                    if (!held && receipt == worker_call::receipt_capacity) receipt = i;
                }
                return receipt != worker_call::receipt_capacity;
            }

            void execute() noexcept {
                if (task) {
                    result = task(context);
                    // Timeout can precede claim or race the completion CAS. Only
                    // the AP retires detached work, after the last context access.
                    if (transition(phase::running, phase::joined)) return;
                    if (load() != phase::detached) return;
                    if (token) __atomic_store_n(&retired[receipt], token, __ATOMIC_RELEASE);
                    publish(phase::idle);
                } else {
                    fn(context);
                    transition(phase::running, phase::complete);
                }
            }
        };

        constinit mailbox workers[HOST_AP_LIMIT]{};
        constinit mailbox bsp_work{};
        bsp_callback bsp_handler{};
        uint64_t bsp_value{};
        unsigned count{};
        uint32_t bsp{};

        bool run_bsp(void *) noexcept { return bsp_handler(bsp_value); }

        bool online_peer(uint32_t source) noexcept {
            for (unsigned i = 0; i < count; ++i)
                if (workers[i].target == source) return ref().ap_online(workers[i].handle);
            return false;
        }

        mailbox *lookup(ap_ref handle) noexcept {
            return handle.slot < count && ref().current_id() == bsp ? &workers[handle.slot] : nullptr;
        }

        // A late interrupt after a cancelled send must still receive EOI. Never execute on IST.
        void interrupt(void *raw) noexcept {
            auto &m = *static_cast<mailbox *>(raw);
            if (m.wake == wake_mode::poll) {
                // Kicks interrupt guest execution. Only the polling loop claims work.
                ref().apic_eoi(m.local);
                return;
            }
            if (!native::acknowledge_ipi(m.local))
                m.publish(phase::failed);
            else
                m.transition(phase::queued, phase::running);
        }

        void worker(void *raw) noexcept {
            auto &m = *static_cast<mailbox *>(raw);
            m.local = native::local_apic(m.handle);
            if (!m.local || ref().current_id() != m.target ||
                (m.wake == wake_mode::ipi && !native::prepare_ipi(m.local))) {
                m.publish(phase::failed);
                return;
            }
            ref().set_ipi_handler(interrupt, &m);
            ref().publish_online(m.handle);
            for (;;) {
                if (m.wake == wake_mode::ipi) {
                    native::wait_ipi();
                    if (m.load() == phase::failed)
                        return;
                    if (m.load() != phase::running)
                        continue;
                } else {
                    const auto state = m.load();
                    if (state != phase::detached &&
                        (state != phase::queued || !m.transition(phase::queued, phase::running))) {
                        __asm__ volatile("pause");
                        continue;
                    }
                }
                if (!m.fn && !m.task) {
                    native::mark_offline(m.handle);
                    m.publish(phase::parked);
                    return; // ap_entry retains the stack and halts with IF clear.
                }
                m.execute();
            }
        }

        call_result submit(ap_ref h, ap_callback fn, void *context, unsigned spins) noexcept {
            auto *m = lookup(h);
            if (!m)
                return call_result::invalid;
            ap_fault fault{};
            const auto status = m->load();
            if (status == phase::failed || ref().read_ap_fault(h, fault))
                return call_result::fault;
            if (status == phase::parked)
                return call_result::parked;
            if (status != phase::idle)
                return call_result::busy;
            if (!ref().ap_online(h))
                return call_result::invalid;
            if (!m->transition(phase::idle, phase::filling))
                return m->load() == phase::failed ? call_result::fault : call_result::busy;
            m->task = nullptr;
            m->fn = fn;
            m->context = context;
            // A delayed IPI may have latched a terminal EOI failure since the idle check.
            if (!m->transition(phase::filling, phase::queued))
                return call_result::fault;
            // ICR timeout can occur after delivery. Only cancellation before claim permits reuse.
            if (m->wake == wake_mode::ipi && !ref().apic_send(m->local, m->target, 0x40) &&
                m->transition(phase::queued, phase::idle))
                return call_result::send_failed;
            return ref().wait(h, spins);
        }
    }

    bool worker_call::reserve(ap_ref h, bool (*fn)(void *) noexcept, void *ctx, uint64_t id) noexcept {
        if (_target || !fn || h.slot >= count) return false;
        auto &m = workers[h.slot];
        if (m.wake != wake_mode::poll || !ref().ap_online(h)) return false;
        const auto source = ref().current_id();
        if (source == m.target) return false;
        if (source != bsp && !online_peer(source)) return false;
        if (!m.transition(phase::idle, phase::filling)) return false;
        if (!m.reserve_receipt(id)) {
            m.publish(phase::idle);
            return false;
        }
        _target = h;
        m.fn = nullptr;
        m.task = fn;
        m.context = ctx;
        return true;
    }

    void worker_call::submit() noexcept {
        if (!_target || !workers[_target.slot].transition(phase::filling, phase::queued)) __builtin_trap();
    }

    bool worker_call::join(unsigned spins, bool &result) noexcept {
        if (!_target) return false;
        auto &m = workers[_target.slot];
        const bool serve = bsp_handler && ref().current_id() == bsp;
        for (;;) {
            const auto state = m.load();
            if (state == phase::joined) {
                result = m.result;
                return true;
            }
            if (state != phase::queued && state != phase::running) __builtin_trap();
            if (!spins) {
                if (!m.transition(state, phase::detached)) continue;
                _target = {};
                return false;
            }
            --spins;
            if (serve && bsp_work.load() == phase::queued && bsp_work.transition(phase::queued, phase::running))
                bsp_work.execute();
            __asm__ volatile("pause");
        }
    }

    void worker_call::release() noexcept {
        if (!_target || !workers[_target.slot].transition(phase::joined, phase::idle)) __builtin_trap();
        _target = {};
    }

    bool svc::collect_retired(ap_ref h, uint64_t id) const noexcept {
        if (!id || h.slot >= count) return false;
        for (auto &record : workers[h.slot].retired) {
            auto expected = id;
            if (__atomic_compare_exchange_n(&record, &expected, uint64_t{}, false, __ATOMIC_ACQ_REL,
                                            __ATOMIC_RELAXED)) return true;
        }
        return false;
    }

    bool svc::drain_worker(ap_ref h, unsigned spins) const noexcept {
        if (h.slot >= count) return false;
        for (;;) {
            const auto state = workers[h.slot].load();
            if (state == phase::idle) return ap_online(h);
            if (state == phase::failed || state == phase::parked || !spins--) return false;
            __asm__ volatile("pause");
        }
    }

    bool svc::request_bsp(uint64_t value, unsigned spins) const noexcept {
        auto &m = bsp_work;
        if (!bsp_handler || !online_peer(current_id()) || !m.transition(phase::idle, phase::filling))
            return false;
        bsp_value = value;
        m.publish(phase::queued);
        for (;;) {
            const auto state = m.load();
            if (state == phase::joined) {
                const bool ok = m.result;
                m.publish(phase::idle);
                return ok;
            }
            if (!spins) {
                // The BSP has no permanent polling loop. Withdraw unclaimed work
                // so a future VM cannot consume an old request. If claimed, the
                // BSP retains the value and releases the slot after execution.
                if (m.transition(state, state == phase::queued ? phase::idle : phase::detached))
                    return false;
                continue;
            }
            --spins;
            __asm__ volatile("pause");
        }
    }

    bool svc::prepare_workers(const syle_boot_info &boot, const topology &top, wake_mode wake, unsigned n,
                              ap_ref *out, bsp_callback handler) const noexcept {
        if (count || !n || n > HOST_AP_LIMIT || !out || current_id() != top.bsp_id ||
            (handler && wake != wake_mode::poll) ||
            (wake != wake_mode::poll && wake != wake_mode::ipi))
            return false;
        void *contexts[HOST_AP_LIMIT]{};
        for (unsigned i = 0; i < n; ++i)
            contexts[i] = &workers[i];
        if (!prepare_aps(boot, top, worker, contexts, n, out))
            return false;
        for (unsigned i = 0; i < n; ++i) {
            workers[i].handle = out[i];
            workers[i].target = top.ap_ids[i];
            workers[i].wake = wake;
        }
        bsp = top.bsp_id;
        bsp_handler = handler;
        bsp_work.task = run_bsp;
        count = n;
        return true;
    }

    call_result svc::call(ap_ref h, ap_callback fn, void *context, unsigned spins) const noexcept {
        return fn ? submit(h, fn, context, spins) : call_result::invalid;
    }

    call_result svc::park(ap_ref h, unsigned spins) const noexcept {
        return submit(h, nullptr, nullptr, spins);
    }

    call_result svc::wait(ap_ref h, unsigned spins) const noexcept {
        auto *m = lookup(h);
        if (!m)
            return call_result::invalid;
        for (;;) {
            ap_fault fault{};
            if (read_ap_fault(h, fault))
                return call_result::fault;
            switch (m->load()) {
                case phase::idle: return call_result::invalid;
                case phase::parked: return call_result::parked;
                case phase::failed: return call_result::fault;
                case phase::joined: return call_result::busy;
                case phase::complete:
                    m->fn = nullptr;
                    m->context = nullptr;
                    return m->transition(phase::complete, phase::idle) ? call_result::done : call_result::fault;
                default: break;
            }
            if (!spins--)
                return call_result::pending;
            __asm__ volatile("pause");
        }
    }
#else
    bool worker_call::reserve(ap_ref, bool (*)(void *) noexcept, void *, uint64_t) noexcept { return false; }
    void worker_call::submit() noexcept { __builtin_trap(); }
    bool worker_call::join(unsigned, bool &) noexcept { return false; }
    void worker_call::release() noexcept { __builtin_trap(); }
    bool svc::collect_retired(ap_ref, uint64_t) const noexcept { return false; }
    bool svc::drain_worker(ap_ref, unsigned) const noexcept { return false; }
    bool svc::request_bsp(uint64_t, unsigned) const noexcept { return false; }
    bool svc::prepare_workers(const syle_boot_info &, const topology &, wake_mode, unsigned, ap_ref *, bsp_callback) const noexcept {
        return false;
    }
    call_result svc::call(ap_ref, ap_callback, void *, unsigned) const noexcept { return call_result::invalid; }
    call_result svc::wait(ap_ref, unsigned) const noexcept { return call_result::invalid; }
    call_result svc::park(ap_ref, unsigned) const noexcept { return call_result::invalid; }
#endif
}  // namespace krnl::cpu
