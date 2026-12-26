#include "vmm.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

extern "C" bool hv_management_register_service(const hv_instance_service *, void *, const void **);

namespace {
    using namespace syle;
    constexpr int quarantine = -SYLE_GUEST_EQUARANTINED;
    constexpr int busy = -SYLE_GUEST_EBUSY;
    constexpr int invalid = -SYLE_GUEST_EINVAL;
    constexpr int absent = -SYLE_GUEST_ENOENT;
    constexpr int failure = -SYLE_GUEST_EBACKEND;
    constexpr uint64_t split = UINT64_C(1) << 62;
    static_assert(SYLE_GUEST_CREATE == 16 && SYLE_GUEST_CONSOLE_SPACE == 25 &&
                  SYLE_GUEST_CREATE_SECONDARY == 26 && SYLE_GUEST_REAP_SECONDARY == 27 && SYLE_GUEST_ROUND == 28);

    int64_t call(uint64_t op, uint64_t handle = 0, uint64_t arg = 0) {
        return hv_management_call(op, handle, arg);
    }

    struct slot {
        vmm *owner{};
        bool acquired{}, prepared{}, fail_acquire{}, fail_release{}, fail_prepare{}, fail_stop{}, fail_drop{}, fail_drain{};
        unsigned starts{}, stops{}, drops{}, drains{}, position{};
        int result{};
        uint8_t byte{};
        const void *identity{};
    } a, b;
    std::atomic<unsigned> sequence{};
    auto &get(void *p) { return *static_cast<slot *>(p); }
    const hv_instance_resources resources{
        [](void *p) {
            auto &s = get(p);
            assert(!s.acquired && (&s == &a || a.acquired));
            s.acquired = true;
            return int(s.fail_acquire);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.acquired && !s.prepared && (&s == &b || !b.acquired));
            if (s.fail_release) return 1;
            s.acquired = false;
            return 0;
        }};
    const hv_instance_service service{[](void *p) {
        auto &s = get(p);
        assert(!s.prepared);
        ++s.drains;
        return int(s.fail_drain);
    }};
    const guest_backend backend{
        [](void *p, uint64_t profile) {
            auto &s = get(p);
            assert(!s.prepared && s.acquired && (profile == 1 || (profile == 2 && &s == &a)));
            assert(hv_management_register_service(&service, &s, &s.identity));
            assert(s.identity == &s.owner->arch());
            assert(call(SYLE_GUEST_REAP) == busy && call(SYLE_GUEST_REAP_SECONDARY) == busy);
            s.prepared = true;
            return int(s.fail_prepare);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared && s.acquired);
            assert(hv_disable() == busy && hv_management_exit() == busy);
            s.position = ++sequence;
            ++s.starts;
            return s.result;
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared);
            ++s.stops;
            return int(s.fail_stop);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared);
            ++s.drops;
            if (s.fail_drop) return 1;
            s.prepared = false;
            return 0;
        },
        [](void *p, uint8_t byte) { get(p).byte = byte; return 0; },
        [](void *p) { return int(get(p).byte); },
        [](void *) { return 16; }};

    struct dispatch {
        enum mode { both, duplicate, missing, timeout } action{};
        bool waiting{};
        management_step deferred{};
        void *argument{};
        unsigned rounds{}, solo{};

        static bool drain(void *p) noexcept { return !static_cast<dispatch *>(p)->waiting; }
        static bool execute(void *p, bool secondary_first, management_step step, void *one, void *two) noexcept {
            auto &d = *static_cast<dispatch *>(p);
            if (one) {
                assert(secondary_first == bool(d.rounds++ % 2));
            } else {
                assert(secondary_first && two);
                ++d.solo;
            }
            if (d.action == timeout) {
                d.waiting = true;
                d.deferred = step;
                d.argument = two;
                if (one) assert(step(one));
                return false;
            }
            if (d.action == missing) return true;
            std::thread ap([=] { (void)step(two); });
            if (one) (void)step(one);
            if (d.action == duplicate) assert(!step(one));
            ap.join();
            return true;
        }
    } workers;
}

int main(int argc, char **) {
    assert(!register_secondary(backend, &b, resources, &b));
    a.owner = register_machine(backend, &a, resources, &a);
    assert(a.owner && !register_machine(backend, &a, resources, &a));
    assert(!register_secondary({}, &b, resources, &b));
    if (argc > 1) {
        assert(hv_management_exit() == 0 && !a.acquired && !b.acquired);
        assert(!register_secondary(backend, &b, resources, &b));
        return 0;
    }
    b.owner = register_secondary(backend, &b, resources, &b);
    assert(b.owner && !register_secondary(backend, &b, resources, &b));
    assert(&a.owner->mem() != &b.owner->mem() && &a.owner->dev() != &b.owner->dev());
    a.fail_acquire = true;
    assert(hv_enable() == quarantine && !a.acquired && !b.acquired);
    a.fail_acquire = false;
    b.fail_acquire = b.fail_release = true;
    assert(hv_enable() == quarantine && a.acquired && b.acquired);
    b.fail_acquire = b.fail_release = false;
    assert(hv_enable() == quarantine && call(SYLE_GUEST_CREATE, 0, 1) == quarantine && !a.prepared);
    assert(!hv_disable() && !a.acquired && !b.acquired);
    assert(!hv_enable() && !hv_enable());
    assert(call(SYLE_GUEST_CREATE_SECONDARY, 1, 1) == invalid);
    for (auto arg : {0u, 2u, 257u}) assert(call(SYLE_GUEST_CREATE_SECONDARY, 0, arg) == invalid);
    assert(!b.prepared && !b.drops);
    auto x = call(SYLE_GUEST_CREATE, 0, 2);
    assert(x == 1 && !call(SYLE_GUEST_START, x));
    b.fail_prepare = b.fail_drop = true;
    assert(call(SYLE_GUEST_CREATE_SECONDARY, 0, 1) == quarantine);
    assert(!call(SYLE_GUEST_STEP, x) && b.prepared);
    b.fail_prepare = b.fail_drop = false;
    assert(!call(SYLE_GUEST_REAP_SECONDARY) && !b.prepared && a.prepared);
    auto y = call(SYLE_GUEST_CREATE_SECONDARY, 0, 1);
    assert(y == int64_t(split + 2) && a.identity != b.identity);
    const auto before = sequence.load();
    assert(call(SYLE_GUEST_ROUND, x, y) == -SYLE_GUEST_ESTATE);
    assert(call(SYLE_GUEST_ROUND, y, x) == invalid && call(SYLE_GUEST_ROUND, x, 0) == invalid);
    assert(call(SYLE_GUEST_REAP, y) == invalid && call(SYLE_GUEST_REAP_SECONDARY, 0, 1) == invalid);
    assert(call(SYLE_GUEST_DESTROY, y, 1) == invalid && call(SYLE_GUEST_DESTROY, y - 1) == absent);
    assert(sequence == before && !a.stops && !a.drops && b.drops == 2);
    assert(!call(SYLE_GUEST_START, y));
    assert(!call(SYLE_GUEST_CONSOLE_SEND, x, 1) && !call(SYLE_GUEST_CONSOLE_SEND, y, 2));
    assert(call(SYLE_GUEST_CONSOLE_RECV, x) == 1 && call(SYLE_GUEST_CONSOLE_RECV, y) == 2);
    for (unsigned i = 0; i < 32; ++i) {
        assert(!call(SYLE_GUEST_ROUND, x, y));
        assert((a.position < b.position) == !(i % 2));
    }
    assert(!call(SYLE_GUEST_STOP, x) && !call(SYLE_GUEST_STEP, y) && !call(SYLE_GUEST_START, x));
    assert(!call(SYLE_GUEST_STOP, y) && !call(SYLE_GUEST_STEP, x) && !call(SYLE_GUEST_START, y));
    assert(register_round_executor(dispatch::execute, &workers, dispatch::drain));
    assert(!register_round_executor(dispatch::execute, &workers));
    assert(call(SYLE_GUEST_STEP, y, 1) == invalid && call(SYLE_GUEST_START, y) == -SYLE_GUEST_ESTATE);
    assert(!call(SYLE_GUEST_STEP, x) && !workers.solo);
    assert(!call(SYLE_GUEST_STEP, y) && workers.solo == 1);
    assert(!call(SYLE_GUEST_STOP, y) && !call(SYLE_GUEST_START, y) && workers.solo == 2);
    for (unsigned i = 0; i < 64; ++i) {
        auto &victim = i % 2 ? x : y;
        const auto old = victim;
        assert(!call(SYLE_GUEST_DESTROY, old));
        assert(!call(SYLE_GUEST_STEP, i % 2 ? y : x));
        victim = call(i % 2 ? SYLE_GUEST_CREATE : SYLE_GUEST_CREATE_SECONDARY, 0, 1);
        assert(victim == old + 1 && !call(SYLE_GUEST_START, victim));
        const unsigned count = sequence;
        assert(call(SYLE_GUEST_DESTROY, old) == absent && call(SYLE_GUEST_STEP, old) == absent);
        assert(call(SYLE_GUEST_ROUND, i % 2 ? old : x, i % 2 ? y : old) == absent && sequence == count);
        assert(!call(SYLE_GUEST_ROUND, x, y) && sequence == count + 2);
    }
    assert(workers.solo == 66);
    workers.action = dispatch::duplicate;
    const unsigned count = sequence;
    assert(call(SYLE_GUEST_ROUND, x, y) == failure && sequence == count + 2);
    workers.action = dispatch::missing;
    assert(call(SYLE_GUEST_ROUND, x, y) == failure && sequence == count + 2);
    workers.action = dispatch::timeout;
    assert(call(SYLE_GUEST_ROUND, x, y) == failure && sequence == count + 3);
    assert(call(SYLE_GUEST_STATUS, y) == busy && call(SYLE_GUEST_REAP) == busy && call(SYLE_GUEST_DESTROY, x) == busy);
    assert(hv_enable() == busy && hv_disable() == busy && hv_management_exit() == busy);
    assert(workers.deferred(workers.argument) && sequence == count + 4);
    workers.waiting = false;
    assert(call(SYLE_GUEST_STEP, y) == failure && workers.waiting && sequence == count + 4);
    assert(call(SYLE_GUEST_REAP_SECONDARY) == busy && hv_disable() == busy);
    assert(workers.deferred(workers.argument) && sequence == count + 5);
    workers.waiting = false;
    workers.action = dispatch::both;
    b.result = SYLE_GUEST_POWERED_OFF;
    assert(call(SYLE_GUEST_ROUND, x, y) == SYLE_GUEST_POWERED_OFF);
    assert(call(SYLE_GUEST_STATUS, y) == SYLE_GUEST_POWERED_OFF && !hv_management_powered_off());
    b.result = 0;
    assert(!call(SYLE_GUEST_START, y));
    a.result = 1;
    const auto previous = b.starts;
    assert(call(SYLE_GUEST_ROUND, x, y) == failure && b.starts == previous + 1);
    assert(call(SYLE_GUEST_STATUS, x) == SYLE_GUEST_QUARANTINED);
    a.fail_stop = true;
    assert(call(SYLE_GUEST_DESTROY, x) == quarantine && !call(SYLE_GUEST_STEP, y));
    a.fail_stop = false;
    a.result = 0;
    assert(!call(SYLE_GUEST_REAP) && !call(SYLE_GUEST_STEP, y));
    b.fail_drain = true;
    assert(hv_disable() == quarantine && a.acquired && b.acquired);
    b.fail_drain = false;
    assert(!hv_disable() && !a.acquired && !b.acquired && a.drains && b.drains);
    assert(!hv_enable());
    assert(call(SYLE_GUEST_CREATE, 0, 1) == x + 1 && call(SYLE_GUEST_CREATE_SECONDARY, 0, 1) == y + 1);
    a.fail_release = true;
    assert(hv_management_exit() == quarantine && !b.acquired && a.acquired);
    a.fail_release = false;
    assert(!hv_management_exit() && !a.acquired && !a.prepared && !b.prepared);
    assert(hv_management_exit() == -SYLE_GUEST_EPERM && !register_machine(backend, &a, resources, &a));
    std::puts("Dual VMM: independent handles, services, round scheduling, late AP, failure isolation and retry PASS");
}
