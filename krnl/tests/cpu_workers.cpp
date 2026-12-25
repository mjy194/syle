#include "../cpu/ap_native.hpp"
#include <atomic>
#include <cassert>
#include <cstring>
#include <thread>

using namespace krnl::cpu;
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
    constexpr unsigned budget = 10000000;

    void slow(void *p) noexcept {
        assert(id == 1 && ref().park({1}, 0) == call_result::invalid);
        entered = true;
        while (!proceed) std::this_thread::yield();
        ++*static_cast<unsigned *>(p);
    }
    void record(void *p) noexcept { *static_cast<unsigned *>(p) += id; }
}

namespace krnl::cpu {
    svc &ref() noexcept { static svc cpu; return cpu; }
    uint32_t svc::current_id() const noexcept { return id; }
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
    void native::mark_offline(ap_ref h) noexcept { aps[h.slot].online = false; }
    void svc::publish_online(ap_ref h) const noexcept { aps[h.slot].online = true; }
    bool svc::ap_online(ap_ref h) const noexcept { return aps[h.slot].online; }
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
    const bool ipi = !std::strcmp(argv[1], "ipi");
    const auto mode = ipi ? wake_mode::ipi : wake_mode::poll;
    auto &cpu = ref();
    ap_ref h[2];
    topology top{0, 0, {1, 2}, 3, true};
    assert(!cpu.prepare_workers({}, top, mode, 3, h));
    assert(cpu.prepare_workers({}, top, mode, 2, h));
    assert(!cpu.prepare_workers({}, top, mode, 2, h));
    unsigned a = 0, b = 0;
    assert(cpu.call(h[0], record, &a, 0) == call_result::invalid);
    auto run = [](unsigned i) { id = i + 1; launch(aps[i].context); };
    std::thread first(run, 0), second(run, 1);
    while (!aps[0].online || !aps[1].online) std::this_thread::yield();
    assert(cpu.call({}, record, &a, 0) == call_result::invalid);
    assert(cpu.call(h[0], nullptr, &a, 0) == call_result::invalid);
    if (ipi) {
        reject = true;
        assert(cpu.call(h[0], record, &a, 0) == call_result::send_failed);
        reject = false;
        late_failure = true;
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
