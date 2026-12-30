#include "multi_vm_fixture.hpp"

namespace {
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
    assert(&a.owner->controller() == &b.owner->controller());
    assert(a.owner->vm_id() == 1u && b.owner->vm_id() == 2u);
    {
        auto &ctrl = a.owner->controller();
        struct fake_mem {
            uint64_t next_hpa{UINT64_C(0x30000000)};
            unsigned allocs{};
            ::vmm::free_rc free_mode{::vmm::free_rc::ok};
        } mem_bk{};
        struct fake_dev {
            ::vmm::free_rc revoke_mode{::vmm::free_rc::ok};
        } dev_bk{};
        assert(ctrl.bind_mem_backend({
            [](void *raw, uint64_t vm_id, uint64_t sz, uint32_t, hv_phys_ext &out) noexcept {
                assert(vm_id == 1u || vm_id == 2u);
                auto &m = *static_cast<fake_mem *>(raw);
                ++m.allocs;
                out = {m.next_hpa, sz, nullptr};
                m.next_hpa += sz;
                return true;
            },
            [](void *raw, uint64_t vm_id, const hv_phys_ext &) noexcept {
                assert(vm_id == 1u || vm_id == 2u);
                return static_cast<fake_mem *>(raw)->free_mode;
            }}, &mem_bk));
        assert(ctrl.bind_dev_backend({
            [](void *, uint64_t, uint16_t, uint8_t, uint16_t &irqs) noexcept { irqs = 1u; return true; },
            [](void *raw, uint64_t, uint16_t, uint8_t) noexcept { return static_cast<fake_dev *>(raw)->revoke_mode; }}, &dev_bk));

        // 1. Global memory budget enforced across A & B.
        assert(ctrl.set_global_budget(3u * 4096u));
        assert(a.owner->set_budget(2u * 4096u) && b.owner->set_budget(2u * 4096u));
        ::vmm::mem_grant ga{}, gb{}, reject_g{};
        assert(a.owner->alloc_mem(2u * 4096u, 0u, ga));
        assert(b.owner->alloc_mem(4096u, 0u, gb));
        const unsigned allocs_before = mem_bk.allocs;
        assert(!b.owner->alloc_mem(4096u, 0u, reject_g) && mem_bk.allocs == allocs_before);

        // 2. Cross-VM memory share window (A -> B RO ok, W rejected).
        const uint64_t sp_a = ctrl.open_mem_space(a.owner->vm_id());
        const uint64_t sp_b = ctrl.open_mem_space(b.owner->vm_id());
        assert(sp_a != 0u && sp_b != 0u);
        assert(a.owner->authorize_mem(ga, 0x10000u, 3u, 6u));
        assert(!a.owner->share_mem(ga, b.owner->vm_id(), 0x20000u, 7u));
        assert(a.owner->share_mem(ga, b.owner->vm_id(), 0x20000u, 1u));
        assert(ctrl.mem_window_allows(sp_b, 0x20000u, ga.ext.hpa, 4096u, 1u, 6u));
        assert(!ctrl.mem_window_allows(sp_b, 0x20000u, ga.ext.hpa, 4096u, 2u, 6u));
        ctrl.close_mem_space(sp_b);
        ctrl.close_mem_space(sp_a);

        // 3. Cross-VM PCI BDF mutual exclusion via single global vmm::admit.
        krnl::dev::pci::desc pci{};
        pci.loc = {0u, 0u, 6u, 0u};
        pci.cls = 0x010802u;
        pci.hdr = 0u;
        pci.has_msix = true;
        pci.dma_ok = true;
        assert(ctrl.register_pci_from_krnl(&pci, 1u, false, {}));
        ::vmm::pt_grant pa{}, pb{};
        assert(a.owner->assign_dev(pci.loc.packed(), pa));
        assert(!b.owner->can_assign_dev(pci.loc.packed()));
        assert(!b.owner->assign_dev(pci.loc.packed(), pb));
        uint64_t dev_owner = 0u;
        assert(ctrl.dev_owner(pci.loc.packed(), dev_owner) && dev_owner == a.owner->vm_id());

        // Clean up before lifecycle assertions.
        assert(a.owner->try_revoke_dev(pa));
        assert(a.owner->try_free_mem(ga) && b.owner->try_free_mem(gb));
        assert(ctrl.set_global_budget(0u));
        assert(a.owner->set_budget(0u) && b.owner->set_budget(0u));
    }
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
    for (auto arg : {0u, 2u, 258u}) assert(call(SYLE_GUEST_CREATE_SECONDARY, 0, arg) == invalid);
    assert(!b.prepared && !b.drops);
    auto x = call(SYLE_GUEST_CREATE, 0, 2);
    assert(x == 1 && !call(SYLE_GUEST_START, x));
    b.fail_prepare = b.fail_drop = true;
    assert(call(SYLE_GUEST_CREATE_SECONDARY, 0, 1) == quarantine);
    assert(!call(SYLE_GUEST_STEP, x) && b.prepared);
    b.fail_prepare = b.fail_drop = false;
    assert(!call(SYLE_GUEST_REAP_SECONDARY) && !b.prepared && a.prepared);
    auto y = call(SYLE_GUEST_CREATE_SECONDARY, 0, 257);
    assert(b.create_argument == 257);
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
    const int64_t x2 = call(SYLE_GUEST_CREATE, 0, 1);
    const int64_t y2 = call(SYLE_GUEST_CREATE_SECONDARY, 0, 1);
    assert(x2 == x + 1 && y2 == y + 1);
    {
        // 4. Single-slot drain isolation: destroying B succeeds while A retains active/quarantined memory & PCI device.
        auto &ctrl = a.owner->controller();
        struct drain_mem {
            uint64_t next_hpa{UINT64_C(0x31000000)};
            ::vmm::free_rc mode{::vmm::free_rc::retry};
        } dm{};
        struct drain_dev {
            ::vmm::free_rc mode{::vmm::free_rc::retry};
        } dd{};
        assert(ctrl.bind_mem_backend({
            [](void *raw, uint64_t, uint64_t sz, uint32_t, hv_phys_ext &out) noexcept {
                auto &m = *static_cast<drain_mem *>(raw);
                out = {m.next_hpa, sz, nullptr};
                m.next_hpa += sz;
                return true;
            },
            [](void *raw, uint64_t, const hv_phys_ext &) noexcept {
                return static_cast<drain_mem *>(raw)->mode;
            }}, &dm));
        assert(ctrl.bind_dev_backend({
            [](void *, uint64_t, uint16_t, uint8_t, uint16_t &irqs) noexcept { irqs = 1u; return true; },
            [](void *raw, uint64_t, uint16_t, uint8_t) noexcept { return static_cast<drain_dev *>(raw)->mode; }}, &dd));
        ::vmm::mem_grant ga{};
        ::vmm::pt_grant pa{};
        assert(a.owner->alloc_mem(4096u, 0u, ga));
        assert(a.owner->assign_dev((0u << 8) | (6u << 3), pa));
        assert(!a.owner->try_free_mem(ga) && a.owner->has_retained_mem());
        assert(!a.owner->try_revoke_dev(pa) && a.owner->has_retained_devs());
        // Destroying slot B must succeed without being blocked by slot A, and must NOT reap slot A.
        assert(call(SYLE_GUEST_DESTROY, y2) == 0);
        assert(a.owner->has_retained_devs() && a.owner->has_retained_mem());
        dd.mode = ::vmm::free_rc::ok;
        dm.mode = ::vmm::free_rc::ok;
        assert(a.owner->reap_devs() && a.owner->reap_mem());
    }
    a.fail_release = true;
    assert(hv_management_exit() == quarantine && !b.acquired && a.acquired);
    a.fail_release = false;
    assert(!hv_management_exit() && !a.acquired && !a.prepared && !b.prepared);
    assert(hv_management_exit() == -SYLE_GUEST_EPERM && !register_machine(backend, &a, resources, &a));
    std::puts("Dual VMM: independent handles, services, round scheduling, late AP, failure isolation and retry PASS");
}
