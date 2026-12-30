#include "../../hvpp/mach/host_runtime.hpp"
#include <cassert>
#include <cstdio>
#include <thread>

using namespace syle;
using namespace syle::mach::detail_rt;

static const auto bsp = std::this_thread::get_id();
static unsigned writes;
extern "C" void log_text(const char *s) {
    assert(std::this_thread::get_id() == bsp);
    ++writes;
    std::fputs(s, stdout);
}

int main() {
    static constinit umach_kernel_runtime rt{};
    auto &w = rt.timings();
    assert(&w == &perf_windows[0]);
    auto &a = w.cpus[0];
    auto &b = w.cpus[1];
    w.start_ns = 10;
    a.begin(100);
    a.mark(entry_phase::before, 0, 110);
    b.begin(120);
    b.mark(entry_phase::before, 0, 125);
    b.mark(entry_phase::after, 0, 155);
    b.mark(entry_phase::confirmed_exit, 48, 0);
    b.current.relock = 5;
    b.finish(170, {.guest_phys = 0xfee00020, .valid_fields = kHvExitValidGuestPhys});
    a.mark(entry_phase::after, 0, 190);
    a.mark(entry_phase::confirmed_exit, 10, 0);
    a.finish(200, {});
    assert(a.prepare == 10 && a.guest == 80 && a.post == 10 && a.exits[10].count == 1);
    assert(b.prepare + b.guest + b.post + b.relock == 50 && b.lapic.ticks == 10);
    a.begin(210);
    a.finish(215, {});
    assert(a.skipped == 1 && a.skipped_ticks == 5 && a.post == 10);
    b.begin(300);
    b.finish(299, {});
    assert(b.invalid == 1);
    b.acquire.add(15);
    b.acquire.add(25);
    assert(b.acquire.peak == 25 && b.acquire.ticks == 40);

    static uint8_t batch_bytes[512u * 2u]{};
    static vrw_batch batch{.sectors = 2u, .transfer = nullptr, .bytes = batch_bytes};
    batch.transfer = [](void *p, bool wr, uint64_t lba, unsigned n, uint8_t *buf) {
        return p == &batch && wr && lba == 6 && n == 2 && buf == batch.bytes;
    };
    auto &s = rt.boot_store.store;
    s.ctx = &batch;
    s.batch = &batch;
    s.read = [](void *p, uint64_t lba, uint8_t *buf) { return p == &batch && lba == 1 && buf == batch.bytes; };
    s.write = [](void *p, uint64_t, const uint8_t *) { assert(p == &batch); return false; };
    s.flush = [](void *p) { return p == &batch; };
    vro_block_ops ops{};
    time_block_ops(rt, ops);
    assert(!ops.batch_transfer && ops.read(ops.ctx, 1, batch.bytes));
    assert(!ops.write(ops.ctx, 2, batch.bytes) && ops.flush(ops.ctx));
    ops.batch_transfer = batch.transfer;
    time_block_ops(rt, ops);
    assert(ops.batch_transfer(ops.ctx, true, 6, 2, batch.bytes));
    assert(w.services.write.count == 2 && w.services.read.count == 1 && w.services.flush.count == 1);
    static constinit umach_kernel_runtime peer{};
    rt.generation = 1;
    rt.vcpu_count = 2;
    peer.index = 1;
    assert(&peer.timings() == &perf_windows[1]);
    static constinit umach_kernel_runtime third{};
    third.index = 2;
    assert(&third.timings() == &perf_windows[2]);
    third.timings().start_ns = 42;
    peer.generation = 2;
    peer.vcpu_count = 1;
    umach_kernel_runtime *machines[]{&rt, &peer, &third};
    struct round { bool busy{}; bool pending() const { return busy; } } rounds[3]{};
    std::thread worker([&] {
        peer.timings().start_ns = 1234;
        auto &c = peer.timings().cpus[0];
        c.begin(1);
        c.mark(entry_phase::before, 0, 2);
        c.mark(entry_phase::after, 0, 3);
        c.mark(entry_phase::confirmed_exit, 65535, 0);
        c.finish(8, {});
        assert(c.exits[perf::cpu::overflow].ticks == 5);
        peer.timings().close_at(2234, true); // AP power-off during dispatch
    });
    w.close_at(1010, false);
    assert(!w.end_ns);
    worker.join();
    constexpr auto cutoff = UINT64_C(5000000010);
    rounds[1].busy = true;
    assert(!perf::publish_wave(machines, rounds, 3, cutoff, 2000000));
    rounds[1].busy = false;
    peer.running = true;
    assert(!perf::publish_wave(machines, rounds, 3, cutoff, 2000000));
    assert(!writes && w.start_ns && peer.timings().end_ns == 2234);
    peer.running = false;
    assert(perf::publish_wave(machines, rounds, 3, cutoff, 2000000));
    assert(!w.start_ns && !a.steps && !b.lapic.count && !w.services.write.count);
    assert(!peer.timings().start_ns && !peer.timings().end_ns);
    const auto emitted = writes;
    assert(emitted && perf::publish_wave(machines, rounds, 3, cutoff, 2000000) && writes == emitted);

    // Both periodic windows mature in the same wave despite staggered starts.
    w.start_ns = cutoff + 1;
    peer.timings().start_ns = cutoff + 2;
    assert(perf::publish_wave(machines, rounds, 3, cutoff * 2, 2000000));
    assert(third.timings().start_ns == 42 && !third.timings().end_ns);
    assert(!w.start_ns && !peer.timings().start_ns);
}
