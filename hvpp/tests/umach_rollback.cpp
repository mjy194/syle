#include "../vmm.hpp"
#include <cassert>
#include <cstdio>

namespace {

    struct slot_fixture {
        vmm::mgr::slot *owner{};
        bool held{}, running{};
        bool fail_prepare{}, fail_stop{}, fail_release{};
        unsigned stops{}, releases{};
        uint64_t handle{};

        static int prepare(void *ctx, uint64_t) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            assert(!s.held);
            s.held = true;
            return s.fail_prepare ? 1 : 0;
        }

        static int start(void *ctx) {
            auto &s = *static_cast<slot_fixture *>(ctx);
            assert(s.held);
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
            if (s.fail_release)
                return 1;
            s.held = false;
            return 0;
        }

        int64_t create() {
            const auto rc = owner->call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
            if (rc > 0)
                handle = static_cast<uint64_t>(rc);
            return rc;
        }

        int64_t start_vm() { return owner->call(1, SYLE_GUEST_START, handle, 0); }
        int64_t stop_vm() { return owner->call(1, SYLE_GUEST_STOP, handle, 0); }
        int64_t destroy_vm() { return owner->call(1, SYLE_GUEST_DESTROY, handle, 0); }
        int64_t reap_vm() { return owner->call(1, SYLE_GUEST_REAP, 0, 0); }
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

}  // namespace

int main() {
    auto &ctrl = vmm::management();
    slot_fixture a{}, b{}, c{};
    a.owner = ctrl.register_slot(0, &kBackend, &a, nullptr, nullptr);
    b.owner = ctrl.register_slot(1, &kBackend, &b, nullptr, nullptr);
    c.owner = ctrl.register_slot(2, &kBackend, &c, nullptr, nullptr);
    assert(a.owner && b.owner && c.owner);
    assert(ctrl.group_enable() == 0);

    // 1. 空槽位幂等 REAP，不触发无谓 stop/release。
    for (unsigned i = 0; i < 2; ++i)
        assert(a.reap_vm() == 0 && !a.held && a.stops == 0 && a.releases == 0);

    // 2. prepare 失败 + release 失败进入 QUARANTINED 并滞留资源，不影响同组其它槽位。
    a.fail_prepare = true;
    a.fail_release = true;
    assert(a.create() == -SYLE_GUEST_EQUARANTINED && a.held);
    assert(a.owner->state() == SYLE_GUEST_QUARANTINED);
    assert(a.create() == -SYLE_GUEST_EBUSY);
    assert(a.reap_vm() == -SYLE_GUEST_EQUARANTINED && a.held);

    // 3. 槽位 b、c 正常创建与启动；b 遭遇 STOP 失败进入 QUARANTINED（stop_retry），
    //    重试 STOP 恢复至 STOPPED 并可重新 START；c 遭遇 STOP+RELEASE 失败按序回滚。
    assert(b.create() > 0 && b.start_vm() == 0);
    assert(c.create() > 0 && c.start_vm() == 0);
    b.fail_stop = true;
    assert(b.stop_vm() == -SYLE_GUEST_EQUARANTINED);
    assert(b.owner->state() == SYLE_GUEST_QUARANTINED && b.running);
    assert(b.start_vm() == -SYLE_GUEST_EQUARANTINED);
    b.fail_stop = false;
    assert(b.stop_vm() == 0 && b.owner->state() == SYLE_GUEST_STOPPED && !b.running);
    assert(b.start_vm() == 0 && b.owner->state() == SYLE_GUEST_RUNNING && b.running);

    c.fail_stop = true;
    c.fail_release = true;
    assert(c.stop_vm() == -SYLE_GUEST_EQUARANTINED && c.running);
    assert(c.destroy_vm() == -SYLE_GUEST_EQUARANTINED && c.running && c.held);
    c.fail_stop = false;
    assert(c.destroy_vm() == -SYLE_GUEST_EQUARANTINED && !c.running && c.held);
    c.fail_release = false;
    assert(c.destroy_vm() == 0 && !c.held && c.owner->state() == SYLE_GUEST_EMPTY);

    // 4. 乱序回收并复用全部 3 个槽位（b -> c -> a）。
    assert(b.destroy_vm() == 0 && !b.held);
    assert(b.create() > 0 && b.held);
    assert(c.create() > 0 && c.held);
    a.fail_prepare = false;
    a.fail_release = false;
    assert(a.reap_vm() == 0 && !a.held && a.owner->state() == SYLE_GUEST_EMPTY);
    assert(a.create() > 0 && a.held);

    slot_fixture *all[]{&b, &a, &c};
    for (auto *s : all) {
        assert(s->held && s->start_vm() == 0);
        assert(s->stop_vm() == 0 && s->destroy_vm() == 0 && !s->held);
        assert(s->reap_vm() == 0 && !s->held);
    }

    assert(ctrl.group_disable() == 0);
    assert(ctrl.group_exit() == 0);
    std::puts("vmm_mgr_rollback: empty reap, quarantined STOP retry, retained failures and out-of-order reuse PASS");
    return 0;
}
