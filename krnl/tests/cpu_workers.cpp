#include "../cpu/native.hpp"
#include "../cpu/internal.hpp"
#include "../../hvpp/mach/host_runtime.hpp"
#include "../../hvpp/mach/host_lifetime.hpp"
#include <atomic>
#include <cassert>
#include <cstring>
#include <thread>

using namespace krnl::cpu;
namespace host = syle::mach::detail_rt;
namespace syle::mach::detail_rt {
    static_assert(kMachineCount == 3);
    constinit umach_kernel_runtime guests[kMachineCount]{};
    static unsigned flushed[3]{};
    static std::atomic<bool> bsp_entered{}, bsp_resume{};
    static std::atomic<bool> broadcast_ap1_block{}, broadcast_ap1_entered{};
    bool krnl_hv_pcpu_active(uint32_t cpu) noexcept { return cpu < 3; }
    bool krnl_hv_pcpu_invept(uint32_t cpu, uint64_t root) noexcept {
        assert(cpu == krnl_current_pcpu(nullptr));
        if (root == 0xbad) {
            return cpu != 0;
        }
        if (root == 0xfeed) {
            assert(cpu == 0);
            bsp_entered = true;
            while (!bsp_resume) std::this_thread::yield();
            return true;
        }
        if (root == 0xdead) {
            if (cpu == 1) {
                broadcast_ap1_entered = true;
                while (broadcast_ap1_block) std::this_thread::yield();
            }
            ++flushed[cpu];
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
    void (*bsp_ipi_fn)(void *);
    void *bsp_ipi_arg{};
    std::atomic<bool> bsp_ipi_pending{}, bsp_ipi_stop{}, bsp_ipi_block{}, bsp_ipi_reject{};
    std::atomic<unsigned> bsp_ipi_count{};
    bool reject, late_failure;
    std::atomic<bool> entered{}, proceed{};
    std::atomic<bool> hold_first{};
    constexpr unsigned budget = 10000000;

    void pump_bsp_ipi_loop() {
        id = 0;
        while (!bsp_ipi_stop.load(std::memory_order_acquire)) {
            if (!bsp_ipi_block.load(std::memory_order_acquire) &&
                bsp_ipi_pending.exchange(false, std::memory_order_acq_rel)) {
                ++bsp_ipi_count;
                if (bsp_ipi_fn)
                    bsp_ipi_fn(bsp_ipi_arg);
            } else {
                std::this_thread::yield();
            }
        }
    }

    void slow(void *p) noexcept {
        assert(id == 1 && park_ap({1}, 0) == call_result::invalid);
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
        assert(krnl_pcpu_count(nullptr) == 1 && !launch);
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
        const uint32_t apic_ids[4] = {0u, 1u, 2u, 0x1234u};
        const ap_ref handles[2] = {first, second};
        apic bsp_apic{};
        bsp_apic.x2apic = true;
        krnl::cpu::register_cores(3u, apic_ids, handles, bsp_apic, 4u);
        id = 0x1234;
        assert(krnl_current_pcpu(nullptr) == 3 && krnl_pcpu_count(nullptr) == 3);
        id = 0;
        (void)krnl_host_now_ns(nullptr);
        const auto origin = tmr::origin();
        assert(origin && tmr::tsc_khz());
        for (auto &guest : guests) {
            krnl_coord_lock(guest);
            assert(guest.coord_lock == 1 && krnl_current_pcpu(nullptr) == 0);
            (void)krnl_host_now_ns(nullptr);
            assert(tmr::origin() == origin);
        }
        for (auto &guest : guests) {
            krnl_coord_unlock(guest);
            assert(!guest.coord_lock);
        }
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
        assert(!request_bsp(0x1234, 0)); // BSP cannot submit to itself
        worker_call call;
        bool result{};
        // Block BSP IPI delivery to test timeout -> quarantine -> explicit claim.
        bsp_ipi_block = true;
        bsp_entered = bsp_resume = false;
        const uint64_t bsp_test_tok = next_call_token(first);
        assert(bsp_test_tok != 0u);
        assert(call.reserve(first, [](void *) noexcept {
            // With BSP IPI blocked and BSP not in join, request_bsp times out and quarantines.
            assert(!request_bsp(0x1234, 0));
            assert(krnl::cpu::bsp_quarantined());
            const uint64_t qtok = krnl::cpu::bsp_quarantined_token();
            assert(qtok != 0u);
            // Second request while quarantined must fail.
            assert(!request_bsp(0x1234, 0));
            entered = true;
            // Wait until BSP drains and acks quarantine, then run a live IPI-driven flush.
            while (!proceed) std::this_thread::yield();
            assert(request_bsp(0x1234, budget));
            return true;
        }, nullptr, bsp_test_tok));
        call.submit();
        while (!entered) std::this_thread::yield();
        const uint64_t bsp_qtok = krnl::cpu::bsp_quarantined_token();
        assert(bsp_qtok != 0u && krnl::cpu::bsp_quarantined());
        // Unblock BSP IPI so the delayed request executes on BSP; it must stay quarantined until acked.
        bsp_ipi_block = false;
        while (!krnl::cpu::ack_bsp_quarantine(bsp_qtok)) std::this_thread::yield();
        assert(!krnl::cpu::bsp_quarantined());
        assert(flushed[0] == 4);
        proceed = true;
        assert(call.join(budget, result) && result);
        call.release();
        assert(flushed[0] == 5);
        entered = proceed = false;

        // AP-triggered broadcast INVEPT via BSP IPI while BSP is NOT inside worker_call::join().
        const unsigned ipi_before = bsp_ipi_count.load(std::memory_order_acquire);
        std::atomic<bool> ap_bcast_done{};
        const uint64_t ap_bcast_tok = next_call_token(second);
        assert(call.reserve(second, [](void *raw) noexcept {
            const bool ok = krnl_broadcast_invept(nullptr, 0, 0x1234);
            static_cast<std::atomic<bool> *>(raw)->store(true, std::memory_order_release);
            return ok;
        }, &ap_bcast_done, ap_bcast_tok));
        call.submit();
        // Deliberately wait on atomic instead of entering worker_call::join(), proving IPI drives BSP.
        while (!ap_bcast_done.load(std::memory_order_acquire)) std::this_thread::yield();
        assert(call.join(budget, result) && result);
        call.release();
        assert(bsp_ipi_count.load(std::memory_order_acquire) > ipi_before);
        assert(flushed[0] == 6 && flushed[1] == 3 && flushed[2] == 3);

        // Broadcast timeout injection: AP 1 blocks and times out, AP 2 and BSP still complete,
        // failed bitmap records AP 1, AP 1 stays quarantined until explicitly acknowledged.
        const unsigned f0 = flushed[0], f1 = flushed[1], f2 = flushed[2];
        broadcast_ap1_entered = false;
        broadcast_ap1_block = true;
        assert(!krnl_broadcast_invept(nullptr, 0, 0xdead));
        assert(broadcast_ap1_entered);
        assert(flushed[0] == f0 + 1 && flushed[2] == f2 + 1);
        assert((g_host.invept_failed_mask[0] & (1ULL << 1)) != 0u);
        assert((g_host.invept_failed_mask[0] & (1ULL << 0)) == 0u);
        assert((g_host.invept_failed_mask[0] & (1ULL << 2)) == 0u);
        const uint64_t ap1_qtok = g_host.aps[0].quarantined_token;
        assert(ap1_qtok != 0u && krnl::cpu::at(1).quarantined());
        broadcast_ap1_block = false;
        while (flushed[1] != f1 + 1) std::this_thread::yield();
        // Still quarantined after AP 1 finishes! drain must fail until receipt is claimed.
        assert(!drain_worker(first, 0));
        assert(!krnl_drain_all_aps());
        while (!krnl::cpu::at(1).ack_quarantine(ap1_qtok)) std::this_thread::yield();
        g_host.aps[0].quarantined_token = 0u;
        assert(!krnl::cpu::at(1).quarantined());
        assert(krnl_drain_all_aps());

        // Timeout on krnl_call_on_pcpu: stays quarantined until krnl_is_call_retired claims receipt.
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
        while (!krnl_is_call_retired(nullptr, 1, 7)) std::this_thread::yield();
        assert(!krnl_is_call_retired(nullptr, 2, 7) && !krnl_is_call_retired(nullptr, 1, 7));
        assert(krnl_drain_all_aps() && counter == 4);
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
        uint64_t tok = 0u;
        auto publish = [&] {
            worker_call call;
            assert(work.borrow());
            tok = next_call_token(first);
            assert(tok != 0u);
            assert(call.reserve(first, [](void *p) noexcept {
                entered = true;
                while (!proceed) std::this_thread::yield();
                ++*static_cast<unsigned *>(p);
                return true;
            }, &mailbox, tok));
            call.submit();
            while (!entered) std::this_thread::yield();
            bool result{};
            assert(!call.join(0, result));
        };
        publish();
        auto drain = [&] { return work.drain(running, [&] { return drain_worker(first, 0); }); };
        assert(!drain() && !work.borrow() && !work.begin(mailbox, 1));
        proceed = true;
        // Must remain quarantined after completion until receipt is explicitly claimed.
        while (!collect_retired(first, tok)) std::this_thread::yield();
        assert(drain_worker(first, budget) && mailbox == 1);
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
        const uint64_t tok = next_call_token(first);
        assert(tok != 0u);
        {
            worker_call call;
            assert(call.reserve(first, increment, &value, tok));
            call.submit();
            assert(!call.join(0, result));
        }
        assert(!drain_worker(first, 0) && !value);
        hold_first = false;
        while (!collect_retired(first, tok)) std::this_thread::yield();
        assert(drain_worker(first, budget) && value == 1);
    }

    void exercise_calls(ap_ref first, ap_ref second) {
        unsigned value{};
        bool result{};
        worker_call call, rival;
        // Zero identity and invalid handle must be rejected.
        assert(!call.reserve({}, increment, &value, 1));
        assert(!call.reserve(first, increment, &value, 0));
        assert(call.reserve(first, increment, &value, 1));
        assert(!rival.reserve(first, increment, &value, 2));
        assert(!drain_worker(first, 0));
        assert(call_ap(first, record, &value, 0) == call_result::busy);
        call.submit();
        assert(call.join(budget, result) && !result && value == 1);
        assert(wait_ap(first, 0) == call_result::busy);
        assert(!rival.reserve(first, increment, &value, 2));
        call.release();

        // An actual AP callback can call its peer, but cannot enqueue on itself.
        struct peer_call { ap_ref self, peer; unsigned output; } context{first, second, 0};
        assert(call.reserve(first, [](void *raw) noexcept {
            auto &c = *static_cast<peer_call *>(raw);
            worker_call peer;
            assert(id == 1 && !peer.reserve(c.self, increment, &c.output, 10));
            assert(peer.reserve(c.peer, increment, &c.output, 11));
            peer.submit();
            bool result{};
            assert(peer.join(budget, result) && !result);
            peer.release();
            return true;
        }, &context, 12));
        call.submit();
        assert(call.join(budget, result) && result && context.output == 1);
        call.release();

        // Force timeout while running: mailbox enters quarantine and must not return to idle
        // until collect_retired explicitly claims the receipt.
        auto delayed = [](void *p) noexcept {
            entered = true;
            while (!proceed) std::this_thread::yield();
            return increment(p);
        };
        for (unsigned n = 1; n <= worker_call::receipt_capacity; ++n) {
            entered = proceed = false;
            const unsigned before = value;
            assert(call.reserve(first, delayed, &value, n));
            call.submit();
            while (!entered) std::this_thread::yield();
            assert(!call.join(0, result) && !collect_retired(first, n));
            assert(!drain_worker(first, 0) && !rival.reserve(first, increment, &value, 500 + n));
            proceed = true;
            while (value == before) std::this_thread::yield();
            // Even after completion, quarantined mailbox rejects drain and new reservations.
            assert(worker_quarantined(first));
            assert(!drain_worker(first, 0));
            assert(!rival.reserve(first, increment, &value, 500 + n));
            assert(!collect_retired(second, n));
            while (!collect_retired(first, n)) std::this_thread::yield();
            assert(!collect_retired(first, n));
            assert(!worker_quarantined(first));
            assert(drain_worker(first, budget));
        }
        for (unsigned n = 1; n <= 10000; ++n) {
            assert(call.reserve(first, increment, &value, n));
            call.submit();
            if (call.join(n % 10, result)) {
                assert(result == (value % 2 == 0));
                call.release();
            } else {
                while (!collect_retired(first, n)) std::this_thread::yield();
                assert(drain_worker(first, budget));
            }
            assert(!collect_retired(first, n));
        }
        assert(value == 10001 + worker_call::receipt_capacity);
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
            const bool won = ticket.reserve(r.target, increment, &r.output, next_call_token(r.target));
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
        assert(call.reserve(first, compete, &contenders, next_call_token(first)));
        call.submit();
        const bool bsp_won = compete(&contenders);
        assert(call.join(budget, result) && result != bsp_won && contenders.output == 1);
        call.release();
        entered = proceed = false;
    }
}

namespace krnl::cpu {
    uint32_t current_id() noexcept { return id; }
    uint32_t boot_id(bool) noexcept { return id; }
    bool prepare_aps(const syle_boot_info &, const topology &, void (*fn)(void *), void *const *ctx,
                     unsigned n, ap_ref *out) noexcept {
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
    void apic_eoi(const apic &) noexcept { ++kicks; }
    void native::mark_offline(ap_ref h) noexcept { aps[h.slot].online = false; }
    void publish_online(ap_ref h) noexcept {
        aps[h.slot].online = true;
        while (!h.slot && hold_first) std::this_thread::yield();
    }
    bool ap_online(ap_ref h) noexcept { return aps[h.slot].online && !aps[h.slot].fault; }
    bool read_ap_fault(ap_ref h, ap_fault &) noexcept { return aps[h.slot].fault; }
    void set_ipi_handler(void (*fn)(void *), void *arg) noexcept {
        aps[id-1].handler = fn;
        aps[id-1].arg = arg;
    }
    void set_bsp_ipi_handler(void (*fn)(void *), void *arg) noexcept {
        bsp_ipi_fn = fn;
        bsp_ipi_arg = arg;
    }
    bool apic_send(const apic &, uint32_t target, uint32_t cmd) noexcept {
        if (target == 0 && cmd == 0x40) {
            if (bsp_ipi_reject.load(std::memory_order_acquire)) return false;
            bsp_ipi_pending.store(true, std::memory_order_release);
            return true;
        }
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
    ap_ref h[2];
    topology top{0, 0, {1, 2}, 3, true};
    assert(!prepare_workers({}, top, mode, HOST_AP_LIMIT + 1u, h));
    assert(!prepare_workers({}, top, wake_mode::ipi, 2, h, host::krnl_bsp_invept));
    assert(prepare_workers({}, top, mode, 2, h, ipi ? nullptr : host::krnl_bsp_invept));
    assert(!prepare_workers({}, top, mode, 2, h));
    unsigned a = 0, b = 0;
    assert(call_ap(h[0], record, &a, 0) == call_result::invalid);
    auto run = [](unsigned i) { id = i + 1; launch(aps[i].context); };
    hold_first = !ipi;
    std::thread first(run, 0), second(run, 1);
    std::thread bsp_irq(pump_bsp_ipi_loop);
    while (!aps[0].online || !aps[1].online) std::this_thread::yield();
    assert(call_ap({}, record, &a, 0) == call_result::invalid);
    assert(call_ap(h[0], nullptr, &a, 0) == call_result::invalid);
    if (ipi) {
        worker_call async;
        assert(!async.reserve(h[0], increment, &a, 1));
        reject = true;
        assert(call_ap(h[0], record, &a, 0) == call_result::send_failed);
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
        assert(!drain_worker(h[0], 0) && !rejected.reserve(h[0], increment, &a, 1));
        aps[0].fault = false;
    }
    assert(call_ap(h[0], slow, &a, 0) == call_result::pending);
    late_failure = false;
    while (!entered) std::this_thread::yield();
    assert(call_ap(h[0], record, &a, 0) == call_result::busy);
    assert(park_ap(h[0], 0) == call_result::busy);
    assert(wait_ap(h[0], 20) == call_result::pending);
    for (unsigned i = 1; i <= 1000; ++i)
        assert(call_ap(h[1], record, &b, budget) == call_result::done && b == 2*i);
    proceed = true;
    assert(wait_ap(h[0], budget) == call_result::done && a == 1);
    assert(wait_ap(h[0], 0) == call_result::invalid);
    assert(park_ap(h[0], budget) == call_result::parked);
    assert(!ap_online(h[0]) && park_ap(h[0], 0) == call_result::parked);
    if (ipi) {
        aps[1].bad_eoi = true;
        assert(call_ap(h[1], record, &b, budget) == call_result::fault);
        assert(park_ap(h[1], 0) == call_result::fault && b == 2000);
    } else {
        assert(park_ap(h[1], budget) == call_result::parked);
        aps[1].fault = true;
        assert(wait_ap(h[1], 0) == call_result::fault);
    }
    bsp_ipi_stop.store(true, std::memory_order_release);
    bsp_irq.join();
    first.join();
    second.join();
}
