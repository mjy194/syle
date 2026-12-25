#include "../hv_ap_request.hpp"
#include <atomic>
#include <cassert>
#include <thread>

using syle::mach::detail_rt::ap_request;

int main() {
    ap_request<2> slot{};
    unsigned count{};
    auto run = [](void *p) noexcept { return ++*static_cast<unsigned *>(p) % 2 == 0; };
    assert(slot.reserve(1));
    slot.submit(run, &count);
    assert(slot.execute() && !slot.execute() && !slot.reserve(2));
    assert(slot.wait(0) && !slot.result);
    slot.release();
    for (unsigned id : {2u, 3u}) {
        assert(slot.reserve(id));
        slot.submit(run, &count);
        assert(!slot.wait(0) && !slot.collect(id) && !slot.reserve(4));
        assert(slot.execute());
    }
    assert(!slot.reserve(4) && !slot.collect(1));
    assert(slot.reserve()); // resident cleanup can still run while both receipts are held
    slot.submit(run, &count);
    assert(!slot.wait(0) && slot.execute());
    assert(slot.collect(3) && !slot.collect(3));
    assert(slot.reserve(4));
    slot.submit(run, &count);
    assert(slot.execute() && slot.wait(1));
    slot.release();
    assert(slot.collect(2) && !slot.collect(0));

    std::atomic<bool> stop{};
    std::thread ap([&] { while (!stop.load()) slot.execute(); });
    for (unsigned i = 5; i < 10005; ++i) {
        while (!slot.reserve(i)) std::this_thread::yield();
        slot.submit(run, &count);
        if (slot.wait(i % 10)) {
            assert(slot.result == (count % 2 == 0));
            slot.release();
        } else {
            while (!slot.collect(i)) std::this_thread::yield();
        }
        assert(!slot.collect(i));
    }
    stop = true;
    ap.join();
    assert(count == 10005);
}
