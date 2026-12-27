#include "../cpu/ap_native.hpp"
#include "../hv_host_runtime.hpp"
#include "../hv_host_lifetime.hpp"
#include <atomic>
#include <cassert>
#include <cstring>
#include <thread>

using namespace krnl::cpu;
namespace host = syle::mach::detail_rt;
namespace syle::mach::detail_rt {
    static_assert(kMachineCount == 3);
    constinit umach_kernel_runtime guests[kMachineCount]{};
    thread_local umach_kernel_runtime *selected{};
    umach_kernel_runtime &runtime() noexcept {
        assert(selected);
        return *selected;
    }
    static unsigned flushed[3]{};
    static std::atomic<bool> bsp_entered{}, bsp_resume{};
    bool krnl_hv_pcpu_active(uint32_t cpu) noexcept { return cpu < 3; }
    bool krnl_hv_pcpu_invept(uint32_t cpu, uint64_t root) noexcept {
        assert(cpu == krnl_current_pcpu(nullptr));
        if (root == 0xbad) {
            assert(cpu == 0);
            return false;
        }
        if (root == 0xfeed) {
            assert(cpu == 0);
            bsp_entered = true;
            while (!bsp_resume) std::this_thread::yield();
            return true;
        }
        assert(root == 0x1234);
        ++flushed[cpu];
        return true;
    }
}
namespace {
    struct simulated_ap {
        std::atomic<bool> online{}, interrupt{}, bad_eoi{}, fault{};
        void *context{}, *arg{};
        void (*handler)(void *){};
    } aps[2];
    thread_local unsigned id = 0;
    void (*launch)(void *);
    bool reject, late_failure;
    std::atomic<bool> entered{}, proceed{};
    std::atomic<bool> hold_first{};
    constexpr unsigned budget = 10000000;

    void slow(void *p) noexcept {
        assert(id == 1 && ref().park({1}, 0) == call_result::invalid);
        entered = true;
        while (!proceed) std::this_thread::yield();
        ++*static_cast<unsigned *>(p);
    }
    void record(void *p) noexcept { *static_cast<unsigned *>(p) += id; }
    std::atomic<unsigned> kicks{};
    bool increment(void *p) noexcept { return ++*static_cast<unsigned *>(p) % 2 == 0; }

    void exercise_bsp_only() {
        using namespace host;
        using status = syle::smp_call_status;
        assert(!g_host.host_ap_count && !launch);
        assert(krnl_current_pcpu(nullptr) == 0 && krnl_pcpu_count(nullptr) == 1);
        unsigned counter = 1;
        assert(krnl_call_on_pcpu(nullptr, 0, increment, &counter, 0) == status::ok);
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 1) == status::offline && counter == 2);
        assert(krnl_kick_pcpu(nullptr, 0) && !krnl_kick_pcpu(nullptr, 1));
        assert(krnl_drain_all_aps() && !krnl_is_call_retired(nullptr, 1, 1));
        assert(!krnl_broadcast_invept(nullptr, 0, 0xbad));
        assert(krnl_broadcast_invept(nullptr, 0, 0x1234));
        assert(flushed[0] == 1 && !flushed[1] && !flushed[2]);
        flushed[0] = 0;
    }

    void exercise_host(ap_ref first, ap_ref second) {
        using namespace host;
        using status = syle::smp_call_status;
        // Physical lookup works without a guest, even before the last AP is online.
        assert(krnl_current_pcpu(nullptr) == 0 && krnl_pcpu_count(nullptr) == 1);
        g_host.host_discovered_pcpus = 4;
        g_host.host_online_pcpus = 3;
        g_host.host_ap_count = 2;
        g_host.host_topology_ready = true;
        g_host.host_apic_ids[1] = 1;
        g_host.host_apic_ids[2] = 2;
        g_host.host_apic_ids[3] = 0x1234;
        g_host.aps[0].handle = first;
        g_host.aps[1].handle = second;
        id = 0x1234;
        assert(krnl_current_pcpu(nullptr) == 3 && krnl_pcpu_count(nullptr) == 3);
        id = 0;
        (void)krnl_host_now_ns(nullptr);
        const auto origin = g_host.tsc_origin;
        assert(origin && g_host.tsc_khz);
        for (auto &guest : guests) {
            selected = &guest;
            krnl_coord_lock();
            assert(guest.coord_lock == 1 && krnl_current_pcpu(nullptr) == 0);
            (void)krnl_host_now_ns(nullptr);
            assert(g_host.tsc_origin == origin);
        }
        for (auto &guest : guests) {
            selected = &guest;
            krnl_coord_unlock();
            assert(!guest.coord_lock);
        }
        selected = nullptr;
        unsigned counter = 0;
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 1) == status::offline);
        assert(!krnl_broadcast_invept(nullptr, 0, 0x1234));
        g_host.aps[0].vmx_ready = g_host.aps[1].vmx_ready = 1;
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 0) == status::unsupported);
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 1) == status::failed);
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 2) == status::ok);
        assert(krnl_call_on_pcpu(nullptr, 1, [](void *p) noexcept {
            assert(krnl_current_pcpu(nullptr) == 1);
            assert(!krnl_broadcast_invept(nullptr, 0, 0xbad));
            assert(krnl_broadcast_invept(nullptr, 0, 0x1234));
            assert(krnl_call_on_pcpu(nullptr, 0, increment, p, 4) == status::unsupported);
            return krnl_call_on_pcpu(nullptr, 2, increment, p, 5) == status::failed;
        }, &counter, 3) == status::ok);
        assert(counter == 3 && !krnl_is_call_retired(nullptr, 1, 3));
        assert(krnl_broadcast_invept(nullptr, 0, 0x1234) && krnl_drain_all_aps());
        assert(flushed[0] == 3 && flushed[1] == 2 && flushed[2] == 2);
        assert(!ref().request_bsp(0x1234, 0)); // BSP cannot submit to itself
        worker_call call;
        bool result{};
        // Without a BSP join the request expires before claim. A later join
        // must not pick it up, even with a new operation already pending.
        assert(call.reserve(first, [](void *) noexcept {
            assert(!ref().request_bsp(0x1234, 0));
            entered = true;
            assert(!ref().request_bsp(0xfeed, budget));
            assert(bsp_entered && !ref().request_bsp(0x1234, 0));
            bsp_resume = true;
            return true;
        }, nullptr));
        call.submit();
        while (!entered) std::this_thread::yield();
        assert(call.join(budget, result) && result);
        call.release();
        assert(flushed[0] == 3);
        assert(krnl_call_on_pcpu(nullptr, 2, [](void *) noexcept {
            return krnl_broadcast_invept(nullptr, 0, 0x1234);
        }, nullptr, 9) == status::ok);
        assert(flushed[0] == 4 && flushed[1] == 3 && flushed[2] == 3);
        entered = false;
        auto late = [](void *p) noexcept {
            entered = true;
            while (!proceed) std::this_thread::yield();
            return increment(p);
        };
        assert(krnl_call_on_pcpu(nullptr, 1, late, &counter, 7) == status::timed_out_unconfirmed);
        assert(!krnl_is_call_retired(nullptr, 1, 7));
        assert(krnl_call_on_pcpu(nullptr, 1, increment, &counter, 8) == status::busy);
        proceed = true;
        assert(krnl_drain_all_aps() && counter == 4);
        assert(!krnl_is_call_retired(nullptr, 2, 7) && krnl_is_call_retired(nullptr, 1, 7));
        assert(!krnl_is_call_retired(nullptr, 1, 7));
        entered = proceed = false;
        id = 99;
        assert(krnl_call_on_pcpu(nullptr, 0, increment, &counter, 6) == status::offline);
        assert(!krnl_broadcast_invept(nullptr, 0, 0x1234));
        id = 0;
    }

    void detached_probe(ap_ref first) {
        // Same tokenless call as the M4 probe. Hold the AP across the
        // caller's return and inject an offline report even after retirement.
        struct round { explicit round(unsigned &, unsigned) {} };
        host::resident_round<round> work;
        bool running = false;
        unsigned mailbox{};
        auto publish = [&] {
            worker_call call;
            assert(work.borrow());
            assert(call.reserve(first, [](void *p) noexcept {
                entered = true;
                while (!proceed) std::this_thread::yield();
                ++*static_cast<unsigned *>(p);
                return true;
            }, &mailbox));
            call.submit();
            while (!entered) std::this_thread::yield();
            bool result{};
            assert(!call.join(0, result));
        };
        publish();
        auto drain = [&] { return work.drain(running, [&] { return ref().drain_worker(first, 0); }); };
        assert(!drain() && !work.borrow() && !work.begin(mailbox, 1));
        proceed = true;
        assert(ref().drain_worker(first, budget) && mailbox == 1);
        aps[first.slot].fault = true;
        assert(!drain() && work.pending());
        aps[first.slot].fault = false;
        assert(drain() && !work.pending() && work.borrow());
        work.joined();
        entered = proceed = false;
    }

    void timeout_before_claim(ap_ref first) {
        // The simulated AP is online but blocked just before the poll loop.
        unsigned value{};
        bool result{};
        {
            worker_call call;
            assert(call.reserve(first, increment, &value));
            call.submit();
            assert(!call.join(0, result));
        }
        assert(!ref().drain_worker(first, 0) && !value);
        hold_first = false;
        assert(ref().drain_worker(first, budget) && value == 1);
    }

    void exercise_calls(ap_ref first, ap_ref second) {
        auto &cpu = ref();
        unsigned value{};
        bool result{};
        worker_call call, rival;
        assert(!call.reserve({}, increment, &value));
        assert(call.reserve(first, increment, &value, 1));
        assert(!rival.reserve(first, increment, &value));
        assert(!cpu.drain_worker(first, 0));
        assert(cpu.call(first, record, &value, 0) == call_result::busy);
        call.submit();
        assert(call.join(budget, result) && !result && value == 1);
        assert(cpu.wait(first, 0) == call_result::busy);
        assert(!rival.reserve(first, increment, &value));
        call.release();

        // An actual AP callback can call its peer, but cannot enqueue on itself.
        struct peer_call { ap_ref self, peer; unsigned output; } context{first, second, 0};
        assert(call.reserve(first, [](void *raw) noexcept {
            auto &c = *static_cast<peer_call *>(raw);
            worker_call peer;
            assert(id == 1 && !peer.reserve(c.self, increment, &c.output));
            assert(peer.reserve(c.peer, increment, &c.output));
            peer.submit();
            bool result{};
            assert(peer.join(budget, result) && !result);
            peer.release();
            return true;
        }, &context));
        call.submit();
        assert(call.join(budget, result) && result && context.output == 1);
        call.release();

        // Force timeout while running, then fill every receipt without collecting.
        auto delayed = [](void *p) noexcept {
            entered = true;
            while (!proceed) std::this_thread::yield();
            return increment(p);
        };
        for (unsigned n = 1; n <= worker_call::receipt_capacity; ++n) {
            entered = proceed = false;
            assert(call.reserve(first, delayed, &value, n));
            call.submit();
            while (!entered) std::this_thread::yield();
            assert(!call.join(0, result) && !cpu.collect_retired(first, n));
            assert(!cpu.drain_worker(first, 0) && !rival.reserve(first, increment, &value));
            proceed = true;
            assert(cpu.drain_worker(first, budget));
            assert(!rival.reserve(first, increment, &value, n));
        }
        assert(!rival.reserve(first, increment, &value, 9999));
        assert(call.reserve(first, increment, &value)); // resident cleanup needs no receipt
        call.submit();
        if (call.join(0, result)) call.release();
        assert(cpu.drain_worker(first, budget));
        for (unsigned n = worker_call::receipt_capacity; n; --n) {
            assert(!cpu.collect_retired(second, n));
            assert(cpu.collect_retired(first, n) && !cpu.collect_retired(first, n));
        }
        for (unsigned n = 1; n <= 10000; ++n) {
            assert(call.reserve(first, increment, &value, n));
            call.submit();
            if (call.join(n % 10, result)) {
                assert(result == (value % 2 == 0));
                call.release();
            } else {
                assert(cpu.drain_worker(first, budget) && cpu.collect_retired(first, n));
            }
            assert(!cpu.collect_retired(first, n));
        }
        assert(value == 10002 + worker_call::receipt_capacity);
        // Keep the winner's reservation live until both producers have attempted it.
        struct race {
            ap_ref target;
            std::atomic<unsigned> arrived{}, attempts{};
            unsigned output{};
        } contenders{second};
        auto compete = [](void *p) noexcept {
            auto &r = *static_cast<race *>(p);
            worker_call ticket;
            ++r.arrived;
            while (r.arrived != 2) std::this_thread::yield();
            const bool won = ticket.reserve(r.target, increment, &r.output);
            ++r.attempts;
            while (r.attempts != 2) std::this_thread::yield();
            if (won) {
                ticket.submit();
                bool result{};
                assert(ticket.join(budget, result));
                ticket.release();
            }
            return won;
        };
        assert(call.reserve(first, compete, &contenders));
        call.submit();
        const bool bsp_won = compete(&contenders);
        assert(call.join(budget, result) && result != bsp_won && contenders.output == 1);
        call.release();
        entered = proceed = false;
    }
}

namespace krnl::cpu {
    svc &ref() noexcept { static svc cpu; return cpu; }
    uint32_t svc::current_id() const noexcept { return id; }
    uint32_t svc::boot_id(bool) const noexcept { return id; }
    bool svc::prepare_aps(const syle_boot_info &, const topology &, void (*fn)(void *), void *const *ctx,
                          unsigned n, ap_ref *out) const noexcept {
        assert(n == 2);
        launch = fn;
        for (unsigned i = 0; i < n; ++i) {
            aps[i].context = ctx[i];
            out[i].slot = i;
        }
        return true;
    }
    apic native::local_apic(ap_ref h) noexcept { assert(h.slot + 1u == id); return {{}, true}; }
    bool native::prepare_ipi(const apic &) noexcept { return true; }
    bool native::acknowledge_ipi(const apic &) noexcept { return !aps[id-1].bad_eoi; }
    void svc::apic_eoi(const apic &) const noexcept { ++kicks; }
    void native::mark_offline(ap_ref h) noexcept { aps[h.slot].online = false; }
    void svc::publish_online(ap_ref h) const noexcept {
        aps[h.slot].online = true;
        while (!h.slot && hold_first) std::this_thread::yield();
    }
    bool svc::ap_online(ap_ref h) const noexcept { return aps[h.slot].online && !aps[h.slot].fault; }
    bool svc::read_ap_fault(ap_ref h, ap_fault &) const noexcept { return aps[h.slot].fault; }
    void svc::set_ipi_handler(void (*fn)(void *), void *arg) const noexcept {
        aps[id-1].handler = fn;
        aps[id-1].arg = arg;
    }
    bool svc::apic_send(const apic &, uint32_t target, uint32_t cmd) const noexcept {
        assert(!id && target >= 1 && target <= 2 && cmd == 0x40);
        if (reject) return false;
        aps[target-1].interrupt = true;
        if (late_failure) {
            while (!entered) std::this_thread::yield();
            return false;
        }
        return true;
    }
    void native::wait_ipi() noexcept {
        auto &ap = aps[id-1];
        while (!ap.interrupt.exchange(false)) std::this_thread::yield();
        ap.handler(ap.arg);
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    exercise_bsp_only();
    const bool ipi = !std::strcmp(argv[1], "ipi");
    const auto mode = ipi ? wake_mode::ipi : wake_mode::poll;
    auto &cpu = ref();
    ap_ref h[2];
    topology top{0, 0, {1, 2}, 3, true};
    assert(!cpu.prepare_workers({}, top, mode, HOST_AP_LIMIT + 1u, h));
    assert(!cpu.prepare_workers({}, top, wake_mode::ipi, 2, h, host::krnl_bsp_invept));
    assert(cpu.prepare_workers({}, top, mode, 2, h, ipi ? nullptr : host::krnl_bsp_invept));
    assert(!cpu.prepare_workers({}, top, mode, 2, h));
    unsigned a = 0, b = 0;
    assert(cpu.call(h[0], record, &a, 0) == call_result::invalid);
    auto run = [](unsigned i) { id = i + 1; launch(aps[i].context); };
    hold_first = !ipi;
    std::thread first(run, 0), second(run, 1);
    while (!aps[0].online || !aps[1].online) std::this_thread::yield();
    assert(cpu.call({}, record, &a, 0) == call_result::invalid);
    assert(cpu.call(h[0], nullptr, &a, 0) == call_result::invalid);
    if (ipi) {
        worker_call async;
        assert(!async.reserve(h[0], increment, &a));
        reject = true;
        assert(cpu.call(h[0], record, &a, 0) == call_result::send_failed);
        reject = false;
        late_failure = true;
    } else {
        timeout_before_claim(h[0]);
        aps[0].handler(aps[0].arg);
        assert(kicks == 1);
        exercise_calls(h[0], h[1]);
        exercise_host(h[0], h[1]);
        detached_probe(h[0]);
        aps[0].fault = true;
        worker_call rejected;
        assert(!cpu.drain_worker(h[0], 0) && !rejected.reserve(h[0], increment, &a));
        aps[0].fault = false;
    }
    assert(cpu.call(h[0], slow, &a, 0) == call_result::pending);
    late_failure = false;
    while (!entered) std::this_thread::yield();
    assert(cpu.call(h[0], record, &a, 0) == call_result::busy);
    assert(cpu.park(h[0], 0) == call_result::busy);
    assert(cpu.wait(h[0], 20) == call_result::pending);
    for (unsigned i = 1; i <= 1000; ++i)
        assert(cpu.call(h[1], record, &b, budget) == call_result::done && b == 2*i);
    proceed = true;
    assert(cpu.wait(h[0], budget) == call_result::done && a == 1);
    assert(cpu.wait(h[0], 0) == call_result::invalid);
    assert(cpu.park(h[0], budget) == call_result::parked);
    assert(!cpu.ap_online(h[0]) && cpu.park(h[0], 0) == call_result::parked);
    if (ipi) {
        aps[1].bad_eoi = true;
        assert(cpu.call(h[1], record, &b, budget) == call_result::fault);
        assert(cpu.park(h[1], 0) == call_result::fault && b == 2000);
    } else {
        assert(cpu.park(h[1], budget) == call_result::parked);
        aps[1].fault = true;
        assert(cpu.wait(h[1], 0) == call_result::fault);
    }
    first.join();
    second.join();
}
