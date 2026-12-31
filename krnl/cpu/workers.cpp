#include "native.hpp"

namespace krnl::cpu {
    namespace {
        enum class phase : uint32_t {
            idle,
            filling,
            queued,
            running,
            complete,
            joined,
            detached_queued,
            detached_running,
            quarantined,
            parked,
            failed,
        };

        constexpr uint64_t kInternalTokenBit = UINT64_C(1) << 63;
        constexpr uint64_t kGenMask = (UINT64_C(1) << 47) - 1u;

        uint64_t make_request_token(uint32_t target_core, uint16_t slot, uint64_t generation) noexcept {
            uint64_t g = generation & kGenMask;
            if (!g)
                g = 1u;
            return kInternalTokenBit |
                   (static_cast<uint64_t>(target_core & 0xffu) << 55u) |
                   (static_cast<uint64_t>(slot & 0xffu) << 47u) |
                   g;
        }

        struct alignas(64) mailbox {
            phase status{};
            ap_ref handle{0};  // Overwritten before publication. Keep the entire pool in .bss.
            apic local{};
            uint32_t target{};
            wake_mode wake{};
            ap_callback fn{};
            bool (*task)(void *) noexcept {};
            void *context{};
            bool result{};
            uint64_t generation{};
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

            uint64_t next_token(uint32_t target_core, uint16_t slot) noexcept {
                uint64_t g = __atomic_add_fetch(&generation, 1u, __ATOMIC_RELAXED);
                if ((g & kGenMask) == 0u)
                    g = __atomic_add_fetch(&generation, 1u, __ATOMIC_RELAXED);
                return make_request_token(target_core, slot, g);
            }

            bool reserve_receipt(uint64_t id) noexcept {
                if (!id)
                    return false;
                token = id;
                receipt = worker_call::receipt_capacity;
                for (unsigned i = 0; i < worker_call::receipt_capacity; ++i) {
                    const auto held = __atomic_load_n(&retired[i], __ATOMIC_ACQUIRE);
                    if (held == id) {
                        token = 0u;
                        return false;
                    }
                    if (!held && receipt == worker_call::receipt_capacity)
                        receipt = i;
                }
                if (receipt == worker_call::receipt_capacity) {
                    token = 0u;
                    return false;
                }
                return true;
            }

            void execute() noexcept {
                if (task) {
                    result = task(context);
                    // Timeout can precede claim or race the completion CAS. On timeout,
                    // transition into explicit quarantine BEFORE publishing the receipt,
                    // never returning automatically to phase::idle.
                    if (transition(phase::running, phase::joined))
                        return;
                    if (!transition(phase::detached_running, phase::quarantined))
                        return;
                    __atomic_store_n(&retired[receipt], token, __ATOMIC_RELEASE);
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
        uint64_t bsp_quarantined_tok{};
        unsigned count{};
        uint32_t bsp_apic{};

        bool run_bsp(void *) noexcept { return bsp_handler(bsp_value); }

        bool is_quarantined_phase(phase s) noexcept {
            return s == phase::detached_queued || s == phase::detached_running || s == phase::quarantined;
        }

        mailbox *find_online_peer(uint32_t source) noexcept {
            for (unsigned i = 0; i < count; ++i)
                if (workers[i].target == source)
                    return ap_online(workers[i].handle) ? &workers[i] : nullptr;
            return nullptr;
        }

        bool online_peer(uint32_t source) noexcept {
            return find_online_peer(source) != nullptr;
        }

        bool collect_mailbox_retired(mailbox &m, uint64_t id, bool *out_result) noexcept {
            if (!id)
                return false;
            for (auto &record : m.retired) {
                auto expected = id;
                if (__atomic_compare_exchange_n(&record, &expected, uint64_t{}, false, __ATOMIC_ACQ_REL,
                                                __ATOMIC_RELAXED)) {
                    if (out_result)
                        *out_result = m.result;
                    if (m.token == id) {
                        m.token = 0u;
                        (void)m.transition(phase::quarantined, phase::idle);
                    }
                    return true;
                }
            }
            return false;
        }

        mailbox *lookup(ap_ref handle) noexcept {
            return handle.slot < count && current_id() == bsp_apic ? &workers[handle.slot] : nullptr;
        }

        // Lock-free, allocation-free BSP IPI handler for vector 0x40.
        void bsp_interrupt(void *raw) noexcept {
            auto &m = *static_cast<mailbox *>(raw);
            const auto state = m.load();
            if (state == phase::queued) {
                if (m.transition(phase::queued, phase::running))
                    m.execute();
            } else if (state == phase::detached_queued) {
                if (m.transition(phase::detached_queued, phase::detached_running))
                    m.execute();
            }
            if (m.local)
                apic_eoi(m.local);
        }

        // A late interrupt after a cancelled send must still receive EOI. Never execute on IST.
        void interrupt(void *raw) noexcept {
            auto &m = *static_cast<mailbox *>(raw);
            if (m.wake == wake_mode::poll) {
                // Kicks interrupt guest execution. Only the polling loop claims work.
                apic_eoi(m.local);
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
            if (!m.local || current_id() != m.target ||
                (m.wake == wake_mode::ipi && !native::prepare_ipi(m.local))) {
                m.publish(phase::failed);
                return;
            }
            set_ipi_handler(interrupt, &m);
            publish_online(m.handle);
            for (;;) {
                if (m.wake == wake_mode::ipi) {
                    native::wait_ipi();
                    if (m.load() == phase::failed)
                        return;
                    if (m.load() != phase::running)
                        continue;
                } else {
                    const auto state = m.load();
                    if (state == phase::queued) {
                        if (!m.transition(phase::queued, phase::running)) {
                            __asm__ volatile("pause");
                            continue;
                        }
                    } else if (state == phase::detached_queued) {
                        if (!m.transition(phase::detached_queued, phase::detached_running)) {
                            __asm__ volatile("pause");
                            continue;
                        }
                    } else {
                        __asm__ volatile("pause");
                        continue;
                    }
                }
                if (!m.fn && !m.task) {
                    native::mark_offline(m.handle);
                    m.publish(phase::parked);
                    return;  // ap_entry retains the stack and halts with IF clear.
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
            if (status == phase::failed || read_ap_fault(h, fault))
                return call_result::fault;
            if (status == phase::parked)
                return call_result::parked;
            if (status != phase::idle)
                return call_result::busy;
            if (!ap_online(h))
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
            if (m->wake == wake_mode::ipi && !apic_send(m->local, m->target, 0x40) &&
                m->transition(phase::queued, phase::idle))
                return call_result::send_failed;
            return wait_ap(h, spins);
        }
    }  // namespace

    uint64_t next_call_token(ap_ref h) noexcept {
        if (h.slot >= count)
            return 0u;
        return workers[h.slot].next_token(static_cast<uint32_t>(h.slot) + 1u, h.slot);
    }

    bool worker_quarantined(ap_ref h) noexcept {
        if (h.slot >= count)
            return false;
        return is_quarantined_phase(workers[h.slot].load());
    }

    bool worker_call::reserve(ap_ref h, bool (*fn)(void *) noexcept, void *ctx, uint64_t id) noexcept {
        if (_target || !fn || !id || h.slot >= count)
            return false;
        auto &m = workers[h.slot];
        if (m.wake != wake_mode::poll || !ap_online(h))
            return false;
        const auto source = current_id();
        if (source == m.target)
            return false;
        if (source != bsp_apic && !online_peer(source))
            return false;
        if (!m.transition(phase::idle, phase::filling))
            return false;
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
        if (!_target || !workers[_target.slot].transition(phase::filling, phase::queued))
            __builtin_trap();
    }

    bool worker_call::join(unsigned spins, bool &result) noexcept {
        if (!_target)
            return false;
        auto &m = workers[_target.slot];
        const bool serve = bsp_handler && current_id() == bsp_apic;
        for (;;) {
            const auto state = m.load();
            if (state == phase::joined) {
                result = m.result;
                return true;
            }
            if (state != phase::queued && state != phase::running)
                __builtin_trap();
            if (!spins) {
                const phase next = (state == phase::queued) ? phase::detached_queued : phase::detached_running;
                if (!m.transition(state, next))
                    continue;
                _target = {};
                return false;
            }
            --spins;
            if (serve) {
                const auto bs = bsp_work.load();
                if (bs == phase::queued && bsp_work.transition(phase::queued, phase::running))
                    bsp_work.execute();
                else if (bs == phase::detached_queued &&
                         bsp_work.transition(phase::detached_queued, phase::detached_running))
                    bsp_work.execute();
            }
            __asm__ volatile("pause");
        }
    }

    void worker_call::release() noexcept {
        if (!_target)
            __builtin_trap();
        auto &m = workers[_target.slot];
        m.token = 0u;
        if (!m.transition(phase::joined, phase::idle))
            __builtin_trap();
        _target = {};
    }

    bool collect_retired(ap_ref h, uint64_t id, bool *out_result) noexcept {
        if (!id || h.slot >= count)
            return false;
        return collect_mailbox_retired(workers[h.slot], id, out_result);
    }

    bool drain_worker(ap_ref h, unsigned spins) noexcept {
        if (h.slot >= count)
            return false;
        for (;;) {
            const auto state = workers[h.slot].load();
            if (state == phase::idle)
                return ap_online(h);
            if (state == phase::failed || state == phase::parked || state == phase::quarantined || !spins--)
                return false;
            __asm__ volatile("pause");
        }
    }

    void set_bsp_local_apic(const apic &local) noexcept {
        bsp_work.local = local;
    }

    bool bsp_work_quarantined() noexcept {
        return is_quarantined_phase(bsp_work.load());
    }

    uint64_t bsp_work_quarantined_token() noexcept {
        return __atomic_load_n(&bsp_quarantined_tok, __ATOMIC_ACQUIRE);
    }

    bool collect_bsp_retired(uint64_t id, bool *out_result) noexcept {
        if (!collect_mailbox_retired(bsp_work, id, out_result))
            return false;
        uint64_t expected = id;
        (void)__atomic_compare_exchange_n(&bsp_quarantined_tok, &expected, uint64_t{}, false, __ATOMIC_ACQ_REL,
                                          __ATOMIC_RELAXED);
        return true;
    }

    bool request_bsp(uint64_t value, unsigned spins) noexcept {
        auto &m = bsp_work;
        auto *caller = find_online_peer(current_id());
        if (!bsp_handler || !caller || !m.transition(phase::idle, phase::filling))
            return false;
        const uint64_t tok = m.next_token(0u, 0xffu);
        if (!m.reserve_receipt(tok)) {
            m.publish(phase::idle);
            return false;
        }
        bsp_value = value;
        m.publish(phase::queued);
        if (caller->local)
            (void)apic_send(caller->local, bsp_apic, 0x40u);
        for (;;) {
            const auto state = m.load();
            if (state == phase::joined) {
                const bool ok = m.result;
                m.token = 0u;
                m.publish(phase::idle);
                return ok;
            }
            if (!spins) {
                // Quarantine timed-out BSP requests rather than withdrawing to idle.
                const phase next = (state == phase::queued) ? phase::detached_queued : phase::detached_running;
                if (m.transition(state, next)) {
                    __atomic_store_n(&bsp_quarantined_tok, tok, __ATOMIC_RELEASE);
                    return false;
                }
                continue;
            }
            --spins;
            __asm__ volatile("pause");
        }
    }

    bool prepare_workers(const syle_boot_info &boot, const topology &top, wake_mode wake, unsigned n,
                         ap_ref *out, bsp_callback handler) noexcept {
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
        bsp_apic = top.bsp_id;
        bsp_handler = handler;
        bsp_work.target = top.bsp_id;
        bsp_work.task = run_bsp;
        if (handler)
            set_bsp_ipi_handler(bsp_interrupt, &bsp_work);
        count = n;
        return true;
    }

    call_result call_ap(ap_ref h, ap_callback fn, void *context, unsigned spins) noexcept {
        return fn ? submit(h, fn, context, spins) : call_result::invalid;
    }

    call_result park_ap(ap_ref h, unsigned spins) noexcept {
        return submit(h, nullptr, nullptr, spins);
    }

    call_result wait_ap(ap_ref h, unsigned spins) noexcept {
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
}  // namespace krnl::cpu
