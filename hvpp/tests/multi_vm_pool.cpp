#include "multi_vm_fixture.hpp"

namespace {
    static_assert(SYLE_GUEST_CREATE_TERTIARY == 29 && SYLE_GUEST_REAP_TERTIARY == 30 && SYLE_GUEST_ROUND_POOL == 31);
    constexpr int64_t third = INT64_C(3) << 61;
    constexpr int wrong_state = -SYLE_GUEST_ESTATE;
    constexpr unsigned create[]{SYLE_GUEST_CREATE, SYLE_GUEST_CREATE_SECONDARY, SYLE_GUEST_CREATE_TERTIARY};
    constexpr unsigned reap[]{SYLE_GUEST_REAP, SYLE_GUEST_REAP_SECONDARY, SYLE_GUEST_REAP_TERTIARY};
    slot *const machines[]{&a, &b, &c};

    struct executor {
        enum mode { normal, missing, duplicate, timeout } action{};
        unsigned last{}, calls{};
        void **resident{};
        management_step deferred{};

        static bool drain(void *p) noexcept { return !static_cast<executor *>(p)->deferred; }
        static bool run(void *p, unsigned mask, management_step step, void **args) noexcept {
            auto &self = *static_cast<executor *>(p);
            assert(mask && mask <= 7 && args && (!self.resident || self.resident == args));
            self.resident = args;
            ++self.calls;
            self.last = mask;
            for (unsigned i = 0; i < 3; ++i) assert(bool(args[i]) == bool(mask & (1u << i)));
            if (self.action == timeout) {
                if (mask == 7) assert(step(args[0]));
                self.deferred = step;
                return false;
            }
            if (self.action == missing) return true;
            std::thread workers[3];
            for (unsigned i = 0; i < 3; ++i)
                if (args[i]) workers[i] = std::thread([=] { (void)step(args[i]); });
            for (auto &worker : workers) if (worker.joinable()) worker.join();
            if (self.action == duplicate) assert(!step(args[2]));
            return true;
        }
    } pool;

    void late(unsigned mask, int64_t handle) {
        assert(pool.deferred && pool.last == mask);
        const auto count = sequence.load();
        assert(call(SYLE_GUEST_STATUS, handle) == busy && call(SYLE_GUEST_DESTROY, handle) == busy);
        assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == busy && !hv_management_powered_off());
        for (auto op : reap) assert(call(op) == busy);
        assert(hv_enable() == busy && hv_disable() == busy && hv_management_exit() == busy);
        assert(sequence == count);
        for (unsigned i = mask == 7 ? 1 : 0; i < 3; ++i)
            if (mask & (1u << i)) assert(pool.deferred(pool.resident[i]));
        assert(call(SYLE_GUEST_STATUS, handle) == busy);
        pool.deferred = nullptr;
        assert(call(SYLE_GUEST_STATUS, handle) == SYLE_GUEST_RUNNING);
    }
}

int main() {
    a.owner = register_machine(backend, &a, resources, &a);
    assert(a.owner && !register_tertiary(backend, &c, resources, &c));
    b.owner = register_secondary(backend, &b, resources, &b);
    assert(b.owner && !register_tertiary({}, &c, resources, &c));
    assert(!register_pool_executor(executor::run, &pool, executor::drain));
    c.owner = register_tertiary(backend, &c, resources, &c);
    assert(c.owner && !register_tertiary(backend, &c, resources, &c));
    for (auto *other : {&a, &b}) {
        assert(&other->owner->mem() != &c.owner->mem() && &other->owner->dev() != &c.owner->dev());
    }
    c.fail_acquire = c.fail_release = true;
    assert(hv_enable() == quarantine && a.acquired && b.acquired && c.acquired);
    assert(hv_enable() == quarantine && call(create[0], 0, 1) == quarantine);
    c.fail_acquire = c.fail_release = false;
    assert(!hv_disable() && !a.acquired && !b.acquired && !c.acquired && !hv_enable());
    assert(call(create[1], 0, 2) == invalid && call(create[2], 1, 1) == invalid);
    for (auto arg : {0u, 3u, 257u, 258u}) assert(call(create[2], 0, arg) == invalid);
#ifdef SYLE_NESTED_VMX
    constexpr unsigned profile = SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
    assert(call(create[2], 0, 2) == invalid);
    constexpr unsigned profile = SYLE_GUEST_BOOT_PROFILE;
#endif
    int64_t h[]{call(create[0], 0, 1), call(create[1], 0, 1), 0};
    assert(h[0] == 1 && h[1] == int64_t(split + 1));
    assert(call(SYLE_GUEST_START, h[0]) == -SYLE_GUEST_ENOTSUP && !a.starts);
    assert(!register_pool_executor(executor::run, &pool, nullptr));
    assert(register_pool_executor(executor::run, &pool, executor::drain));
    assert(!register_pool_executor(executor::run, &pool, executor::drain));
    for (unsigned i = 0; i < 2; ++i) assert(!call(SYLE_GUEST_START, h[i]) && pool.last == (1u << i));
    c.fail_prepare = c.fail_drop = true;
    assert(call(create[2], 0, 1) == quarantine && c.prepared);
    assert(!call(SYLE_GUEST_ROUND_POOL, 0, 3) && pool.last == 3);
    assert(call(reap[2], 0, 1) == invalid && call(reap[2], h[1]) == invalid);
    c.fail_prepare = c.fail_drop = false;
    assert(!call(reap[2]) && !c.prepared && a.prepared && b.prepared);
    h[2] = call(create[2], 0, profile);
    assert(h[2] == third + 2 && c.identity != a.identity && c.identity != b.identity);
    const auto before = pool.calls;
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == wrong_state);
    assert(call(SYLE_GUEST_ROUND_POOL, 1, 3) == invalid && call(SYLE_GUEST_ROUND_POOL) == invalid);
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 8) == invalid && call(SYLE_GUEST_ROUND_POOL, 0, UINT64_MAX) == invalid);
    assert(call(SYLE_GUEST_ROUND, h[0], h[2]) == invalid && pool.calls == before);
    pool.action = executor::timeout;
    assert(call(SYLE_GUEST_START, h[2]) == failure);
    late(4, h[2]);
    assert(call(SYLE_GUEST_STEP, h[0]) == failure);
    late(1, h[0]);
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == failure);
    late(7, h[2]);
    pool.action = executor::normal;
    assert(!call(SYLE_GUEST_ROUND, h[0], h[1]) && pool.last == 3);
    for (unsigned i = 0; i < 3; ++i) {
        assert(!call(SYLE_GUEST_STEP, h[i]) && pool.last == (1u << i));
        assert(!call(SYLE_GUEST_CONSOLE_SEND, h[i], i + 1));
    }
    for (unsigned i = 0; i < 3; ++i) assert(call(SYLE_GUEST_CONSOLE_RECV, h[i]) == i + 1);
    for (unsigned mask = 1; mask <= 7; ++mask) {
        for (unsigned i = 0; i < 3; ++i) {
            const bool running = call(SYLE_GUEST_STATUS, h[i]) == SYLE_GUEST_RUNNING;
            if (running != bool(mask & (1u << i))) assert(!call(running ? SYLE_GUEST_STOP : SYLE_GUEST_START, h[i]));
        }
        const auto calls = pool.calls;
        for (unsigned m = 1; m <= 7; ++m) if (m != mask) assert(call(SYLE_GUEST_ROUND_POOL, 0, m) == wrong_state);
        assert(pool.calls == calls && !call(SYLE_GUEST_ROUND_POOL, 0, mask) && pool.last == mask);
    }
    for (unsigned n = 0; n < 48; ++n) {
        const unsigned i = (n * 2 + 1) % 3;
        const auto old = h[i];
        assert(!call(SYLE_GUEST_DESTROY, old) && !call(SYLE_GUEST_ROUND_POOL, 0, 7 ^ (1u << i)));
        h[i] = call(create[i], 0, 1);
        assert(h[i] == old + 1 && !call(SYLE_GUEST_START, h[i]) && pool.last == (1u << i));
        assert(call(SYLE_GUEST_DESTROY, old) == absent && call(SYLE_GUEST_STEP, old) == absent);
        const auto count = sequence.load();
        assert(!call(SYLE_GUEST_ROUND_POOL, 0, 7) && sequence == count + 3);
    }
    pool.action = executor::missing;
    const auto count = sequence.load();
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == failure && sequence == count);
    pool.action = executor::duplicate;
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == failure && sequence == count + 3);
    pool.action = executor::normal;
    c.result = SYLE_GUEST_POWERED_OFF;
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == SYLE_GUEST_POWERED_OFF && !hv_management_powered_off());
    c.result = 0;
    assert(!call(SYLE_GUEST_START, h[2]));
    a.result = SYLE_GUEST_POWERED_OFF;
    c.result = 1;
    assert(call(SYLE_GUEST_ROUND_POOL, 0, 7) == failure && hv_management_powered_off());
    c.fail_stop = true;
    assert(call(reap[2]) == quarantine && !call(SYLE_GUEST_ROUND_POOL, 0, 2));
    c.fail_stop = false;
    assert(!call(reap[2]));
    c.fail_drain = true;
    assert(hv_disable() == quarantine && a.acquired && b.acquired && c.acquired);
    c.fail_drain = false;
    assert(!hv_disable() && !hv_enable());
    for (unsigned i = 0; i < 3; ++i) {
        machines[i]->result = 0;
        assert(call(create[i], 0, 1) == h[i] + 1 && !call(SYLE_GUEST_START, h[i] + 1));
    }
    assert(!call(SYLE_GUEST_ROUND_POOL, 0, 7));
    b.fail_release = true;
    assert(hv_management_exit() == quarantine && !c.acquired && b.acquired && a.acquired);
    b.fail_release = false;
    assert(!hv_management_exit() && !a.acquired && !b.acquired && !c.acquired);
    assert(hv_management_exit() == -SYLE_GUEST_EPERM);
    std::puts("VMM pool: masks, late workers, isolation, rollback and slot reuse PASS");
}
