#include <cassert>
#include <cstdint>
#include <memory>

#include "../vmm.hpp"

namespace {

    struct slot_fixture {
        vmm::mgr::slot *owner{};
        bool held{};
        bool running{};
        bool fail_prepare{};
        bool fail_start{};
        bool fail_stop{};
        bool fail_release{};
        unsigned stops{};
        unsigned releases{};
        int64_t handle{};

        static int prepare(void *ctx, uint64_t) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            assert(!s.held);
            s.held = true;
            return s.fail_prepare ? 1 : 0;
        }

        static int start(void *ctx) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            assert(s.held);
            if (s.fail_start)
                return 1;
            s.running = true;
            return 0;
        }

        static int stop(void *ctx) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            ++s.stops;
            if (s.fail_stop)
                return 1;
            s.running = false;
            return 0;
        }

        static int release(void *ctx) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            ++s.releases;
            assert(!s.running);
            assert(s.owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == -SYLE_GUEST_EBUSY);
            if (s.fail_release)
                return 1;
            s.held = false;
            return 0;
        }

        int64_t create() {
            handle = owner->call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
            return handle;
        }
    };

    constexpr guest_backend kBackend{
        slot_fixture::prepare,
        slot_fixture::start,
        slot_fixture::stop,
        slot_fixture::release,
        nullptr,
        nullptr,
        nullptr,
    };

    constexpr hv_instance_resources kResources{
        [](void *) { return 0; },
        [](void *) { return 0; },
    };

}  // namespace

int main() {
    auto mgr = std::make_unique<vmm::mgr>(1u);
    slot_fixture a{}, b{}, c{};
    a.owner = mgr->register_slot(0u, &kBackend, &a, &kResources, &a);
    b.owner = mgr->register_slot(1u, &kBackend, &b, &kResources, &b);
    c.owner = mgr->register_slot(2u, &kBackend, &c, &kResources, &c);
    assert(a.owner && b.owner && c.owner);
    assert(mgr->group_enable() == 0);

    // 1. 空槽位 REAP 幂等，且非法 CREATE 参数不产生副作用。
    for (unsigned i = 0; i < 2; ++i) {
        assert(a.owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == 0);
        assert(a.owner->state() == SYLE_GUEST_EMPTY && !a.held);
    }
    assert(a.owner->call(1u, SYLE_GUEST_CREATE, 1u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EINVAL);
    assert(a.owner->call(1u, SYLE_GUEST_CREATE, 0u, 0u) == -SYLE_GUEST_EINVAL);
    assert(!a.stops && !a.releases && !a.held);

    // 2. prepare 失败 + release 失败：槽位 A 保留在 QUARANTINED，槽位 B/C 独立推进。
    a.fail_prepare = true;
    a.fail_release = true;
    assert(a.create() == -SYLE_GUEST_EQUARANTINED && a.held);
    assert(a.owner->state() == SYLE_GUEST_QUARANTINED);
    assert(a.create() == -SYLE_GUEST_EBUSY);
    assert(a.owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == -SYLE_GUEST_EQUARANTINED && a.held);

    assert(b.create() > 0 && c.create() > 0);
    assert(b.owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(b.handle), 0u) == 0);
    assert(c.owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(c.handle), 0u) == 0);

    // 3. 槽位 B STOP 失败进入 QUARANTINED (stop_retry)，清除故障后 STOP 重试恢复为 STOPPED。
    b.fail_stop = true;
    assert(b.owner->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(b.handle), 0u) == -SYLE_GUEST_EQUARANTINED);
    assert(b.owner->state() == SYLE_GUEST_QUARANTINED);
    assert(b.owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(b.handle), 0u) == -SYLE_GUEST_EQUARANTINED);
    b.fail_stop = false;
    assert(b.owner->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(b.handle), 0u) == 0);
    assert(b.owner->state() == SYLE_GUEST_STOPPED && !b.running && b.held);
    assert(b.owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(b.handle), 0u) == 0 && b.running);

    // 4. 槽位 C START 失败进入 terminal 隔离态：STOP 不可恢复，必须通过 REAP/DESTROY 回收。
    assert(c.owner->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(c.handle), 0u) == 0);
    c.fail_start = true;
    assert(c.owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(c.handle), 0u) == -SYLE_GUEST_EBACKEND);
    c.fail_start = false;
    assert(c.owner->state() == SYLE_GUEST_QUARANTINED);
    assert(c.owner->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(c.handle), 0u) == -SYLE_GUEST_EQUARANTINED);

    // 5. 乱序回收与满容量复用：先回收 B -> 重建 B -> 回收 C -> 回收 A -> 重建 C 与 A。
    assert(b.owner->call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(b.handle), 0u) == 0);
    assert(!b.held && a.held && c.held);
    assert(b.create() > 0 && b.held);

    assert(c.owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == 0);
    assert(!c.held && a.held && b.held);

    a.fail_prepare = false;
    a.fail_release = false;
    assert(a.owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == 0 && !a.held);
    assert(c.create() > 0 && a.create() > 0);

    slot_fixture *slots[]{&b, &a, &c};
    for (auto *s : slots) {
        assert(s->held && s->owner->state() == SYLE_GUEST_READY);
        assert(s->owner->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(s->handle), 0u) == 0);
        assert(s->owner->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(s->handle), 0u) == 0);
        assert(s->owner->call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(s->handle), 0u) == 0);
        assert(!s->held && s->owner->state() == SYLE_GUEST_EMPTY);
        assert(s->owner->call(1u, SYLE_GUEST_REAP, 0u, 0u) == 0);
    }

    assert(mgr->group_exit() == 0);
    return 0;
}
