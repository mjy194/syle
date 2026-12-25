#include "ap_native.hpp"

namespace krnl::cpu {
#ifdef SYLE_HOST_SMP
    namespace {
        enum class phase : uint32_t { idle, queued, running, complete, parked, failed };

        struct alignas(64) mailbox {
            phase status{};
            ap_ref handle{0}; // Overwritten before publication. Keep the entire pool in .bss.
            apic local{};
            uint32_t target{};
            wake_mode wake{};
            ap_callback fn{};
            void *context{};

            phase load() const noexcept {
                phase value;
                __atomic_load(&status, &value, __ATOMIC_ACQUIRE);
                return value;
            }
            void publish(phase next) noexcept { __atomic_store(&status, &next, __ATOMIC_RELEASE); }
            bool transition(phase expected, phase next) noexcept {
                return __atomic_compare_exchange(&status, &expected, &next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            }
        };

        constinit mailbox workers[HOST_AP_LIMIT]{};
        unsigned count{};
        uint32_t bsp{};

        mailbox *lookup(ap_ref handle) noexcept {
            return handle.slot < count && ref().current_id() == bsp ? &workers[handle.slot] : nullptr;
        }

        // A late interrupt after a cancelled send must still receive EOI. Never execute on IST.
        void interrupt(void *raw) noexcept {
            auto &m = *static_cast<mailbox *>(raw);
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
            if (m.wake == wake_mode::ipi)
                ref().set_ipi_handler(interrupt, &m);
            ref().publish_online(m.handle);
            for (;;) {
                if (m.wake == wake_mode::ipi) {
                    native::wait_ipi();
                    if (m.load() == phase::failed)
                        return;
                    if (m.load() != phase::running)
                        continue;
                } else if (m.load() != phase::queued || !m.transition(phase::queued, phase::running)) {
                    __asm__ volatile("pause");
                    continue;
                }
                if (!m.fn) {
                    native::mark_offline(m.handle);
                    m.publish(phase::parked);
                    return; // ap_entry retains the stack and halts with IF clear.
                }
                m.fn(m.context);
                m.publish(phase::complete);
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
            m->fn = fn;
            m->context = context;
            // A delayed IPI may have latched a terminal EOI failure since the idle check.
            if (!m->transition(phase::idle, phase::queued))
                return call_result::fault;
            // ICR timeout can occur after delivery. Only cancellation before claim permits reuse.
            if (m->wake == wake_mode::ipi && !ref().apic_send(m->local, m->target, 0x40) &&
                m->transition(phase::queued, phase::idle))
                return call_result::send_failed;
            return ref().wait(h, spins);
        }
    }

    bool svc::prepare_workers(const syle_boot_info &boot, const topology &top, wake_mode wake, unsigned n,
                              ap_ref *out) const noexcept {
        if (count || !n || n > HOST_AP_LIMIT || !out || current_id() != top.bsp_id ||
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
    bool svc::prepare_workers(const syle_boot_info &, const topology &, wake_mode, unsigned, ap_ref *) const noexcept {
        return false;
    }
    call_result svc::call(ap_ref, ap_callback, void *, unsigned) const noexcept { return call_result::invalid; }
    call_result svc::wait(ap_ref, unsigned) const noexcept { return call_result::invalid; }
    call_result svc::park(ap_ref, unsigned) const noexcept { return call_result::invalid; }
#endif
}  // namespace krnl::cpu
