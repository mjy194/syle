#include "multi_vm_fixture.hpp"
#include <syle/runtime_profile.h>

namespace {
    static_assert(SYLE_GUEST_CREATE_TERTIARY == 29 && SYLE_GUEST_REAP_TERTIARY == 30 && SYLE_GUEST_ROUND_POOL == 31);
    static_assert(SYLE_GUEST_CREATE_SLOT == 32 && SYLE_GUEST_REAP_SLOT == 33 && SYLE_GUEST_RUNTIME_INFO == 34);
    constexpr int64_t third = INT64_C(3) << 61;
    constexpr int wrong_state = -SYLE_GUEST_ESTATE;
    constexpr unsigned create[]{SYLE_GUEST_CREATE, SYLE_GUEST_CREATE_SECONDARY, SYLE_GUEST_CREATE_TERTIARY};
    constexpr unsigned reap[]{SYLE_GUEST_REAP, SYLE_GUEST_REAP_SECONDARY, SYLE_GUEST_REAP_TERTIARY};
    slot *const machines[]{&a, &b, &c};

    void admission() {
        static unsigned online = 1;
        constexpr auto admit = [](const void *ctx, unsigned width) noexcept {
            constexpr syle_runtime_profile profile{3, {1, 2, 1}, 0, 3};
            const unsigned index = ctx == &a ? 0 : ctx == &b ? 1 : 2;
            return syle_runtime_width(&profile, index, width, online) != 0;
        };
        a.owner = register_machine(backend, &a, resources, &a, admit);
        b.owner = register_secondary(backend, &b, resources, &b, admit);
        c.owner = register_tertiary(backend, &c, resources, &c, admit);
        assert(a.owner && b.owner && c.owner && !hv_enable());
        assert(call(SYLE_GUEST_CREATE_SLOT, 1, 1) == invalid);
        online = 2;
        const uint64_t base[]{0, split, third};
        for (unsigned i = 0; i < 3; ++i) {
            auto &s = *machines[i];
            const unsigned wide = (4u << 8) | SYLE_GUEST_BOOT_PROFILE;
            assert(call(create[i], 0, wide) == invalid);
            assert(call(SYLE_GUEST_CREATE_SLOT, i, wide) == invalid);
            assert(s.owner->call(1, SYLE_GUEST_CREATE, 0, wide) == invalid);
#ifdef SYLE_NESTED_VMX
            assert(call(create[i], 0, wide + 1) == invalid);
#endif
            assert(!s.create_argument && !s.prepared && !s.stops && !s.drops && !s.drains);
            assert(call(SYLE_GUEST_STATUS, base[i] + 1) == absent);
            const auto first = call(SYLE_GUEST_CREATE_SLOT, i, (1u << 8) | 1);
            assert(first == int64_t(base[i] + 1) && !call(SYLE_GUEST_DESTROY, first));
            assert(call(create[i], 0, wide) == invalid && !s.prepared);
            assert(call(create[i], 0, 1) == first + 1);
        }
        assert(!hv_management_exit());
        for (auto *s : machines) assert(!s->prepared && !s->acquired && s->drops == 2);
        std::puts("VMM CREATE: online width, no side effects, continuous generations and clean exit PASS");
    }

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

int main(int argc, char **argv) {
    if (argc == 2 && argv[1][0] == 'a') {
        admission();
        return 0;
    }
    if (argc == 2) {
        const unsigned size = argv[1][0] - '0';
        assert(size >= 1 && size <= 3);
        assert(!register_pool_executor(executor::run, &pool, executor::drain));
        a.owner = register_machine(backend, &a, resources, &a);
        if (size > 1) b.owner = register_secondary(backend, &b, resources, &b);
        if (size > 2) c.owner = register_tertiary(backend, &c, resources, &c);
        assert(register_pool_executor(executor::run, &pool, executor::drain));
        assert(!register_secondary(backend, &b, resources, &b) && !register_tertiary(backend, &c, resources, &c));
        assert(!hv_enable());
        assert(call(SYLE_GUEST_CREATE_SLOT, 3, 1) == invalid && call(SYLE_GUEST_REAP_SLOT, UINT64_MAX) == invalid);
        for (unsigned i = size; i < 3; ++i) {
            assert(call(SYLE_GUEST_CREATE_SLOT, i, 1) == -SYLE_GUEST_ENOTSUP);
            assert(call(SYLE_GUEST_REAP_SLOT, i) == -SYLE_GUEST_ENOTSUP);
            assert(call(create[i], 0, 1) == -SYLE_GUEST_ENOTSUP);
        }
        const uint64_t base[]{0, split, third};
        for (unsigned i = 0; i < size; ++i) {
            assert(call(SYLE_GUEST_CREATE_SLOT, i, (129u << 8) | 1) == invalid);
            assert(call(SYLE_GUEST_CREATE_SLOT, i, (2u << 8) | 3) == invalid);
            unsigned arg = ((128u - i) << SYLE_GUEST_CREATE_VCPU_SHIFT) | SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
            if (i != 1) ++arg;
            else
#endif
                assert(call(SYLE_GUEST_CREATE_SLOT, i, arg + 1) == invalid);
            auto handle = call(SYLE_GUEST_CREATE_SLOT, i, arg);
            assert(handle == int64_t(base[i] + 1) && machines[i]->create_argument == arg);
            assert(!call(SYLE_GUEST_START, handle) && pool.last == (1u << i));
        }
        for (unsigned i = size; i; --i) {
            assert(!call(SYLE_GUEST_ROUND_POOL, 0, (1u << i) - 1));
            assert(call(SYLE_GUEST_REAP_SLOT, i - 1, 1) == invalid);
            assert(!call(SYLE_GUEST_REAP_SLOT, i - 1));
            assert(call(SYLE_GUEST_STATUS, base[i - 1] + 1) == absent);
        }
        assert(!hv_management_exit());
        return 0;
    }
    a.owner = register_machine(backend, &a, resources, &a);
    assert(a.owner && !register_tertiary(backend, &c, resources, &c));
    b.owner = register_secondary(backend, &b, resources, &b);
    assert(b.owner && !register_tertiary({}, &c, resources, &c));
    c.owner = register_tertiary(backend, &c, resources, &c);
    assert(c.owner && !register_tertiary(backend, &c, resources, &c));
    for (auto *other : {&a, &b}) {
        assert(&other->owner->controller() == &c.owner->controller());
        assert(other->owner->vm_id() != c.owner->vm_id());
    }
    assert(a.owner->vm_id() == 1u && b.owner->vm_id() == 2u && c.owner->vm_id() == 3u);
    {
        auto &ctrl = a.owner->controller();
        struct pool_mem {
            uint64_t next_hpa{UINT64_C(0x40000000)};
            unsigned allocs{};
            ::vmm::free_rc free_mode{::vmm::free_rc::ok};
        } pmem{};
        struct pool_dev {
            ::vmm::free_rc revoke_mode{::vmm::free_rc::ok};
        } pdev{};
        assert(ctrl.bind_mem_backend({
            [](void *raw, uint64_t vm_id, uint64_t sz, uint32_t, hv_phys_ext &out) noexcept {
                assert(vm_id >= 1u && vm_id <= 3u);
                auto &m = *static_cast<pool_mem *>(raw);
                ++m.allocs;
                out = {m.next_hpa, sz, nullptr};
                m.next_hpa += sz;
                return true;
            },
            [](void *raw, uint64_t vm_id, const hv_phys_ext &) noexcept {
                assert(vm_id >= 1u && vm_id <= 3u);
                return static_cast<pool_mem *>(raw)->free_mode;
            }}, &pmem));
        assert(ctrl.bind_dev_backend({
            [](void *, uint64_t, uint16_t, uint8_t, uint16_t &irqs) noexcept { irqs = 1u; return true; },
            [](void *raw, uint64_t, uint16_t, uint8_t) noexcept { return static_cast<pool_dev *>(raw)->revoke_mode; }}, &pdev));

        // 3-slot global budget enforcement & cross-VM share A -> C.
        assert(ctrl.set_global_budget(3u * 4096u));
        ::vmm::mem_grant ga{}, gb{}, gc{}, reject_g{};
        assert(a.owner->alloc_mem(4096u, 0u, ga));
        assert(b.owner->alloc_mem(4096u, 0u, gb));
        assert(c.owner->alloc_mem(4096u, 0u, gc));
        const unsigned allocs_before = pmem.allocs;
        assert(!c.owner->alloc_mem(4096u, 0u, reject_g) && pmem.allocs == allocs_before);

        const uint64_t sp_a = ctrl.open_mem_space(a.owner->vm_id());
        const uint64_t sp_c = ctrl.open_mem_space(c.owner->vm_id());
        assert(sp_a != 0u && sp_c != 0u);
        assert(a.owner->authorize_mem(ga, 0x10000u, 3u, 6u));
        assert(a.owner->share_mem(ga, c.owner->vm_id(), 0x30000u, 1u));
        assert(ctrl.mem_window_allows(sp_c, 0x30000u, ga.ext.hpa, 4096u, 1u, 6u));
        assert(!ctrl.mem_window_allows(sp_c, 0x30000u, ga.ext.hpa, 4096u, 2u, 6u));
        ctrl.close_mem_space(sp_c);
        ctrl.close_mem_space(sp_a);

        // Cross-VM PCI BDF mutual exclusion across A/B/C.
        krnl::dev::pci::desc pci{};
        pci.loc = {0u, 0u, 7u, 0u};
        pci.cls = 0x010802u;
        pci.has_msix = true;
        pci.dma_ok = true;
        assert(ctrl.register_pci_from_krnl(&pci, 1u, false, {}));
        ::vmm::pt_grant pa{}, pb{}, pc{};
        assert(a.owner->assign_dev(pci.loc.packed(), pa));
        assert(!b.owner->assign_dev(pci.loc.packed(), pb) && !c.owner->assign_dev(pci.loc.packed(), pc));

        assert(a.owner->try_revoke_dev(pa));
        assert(a.owner->try_free_mem(ga) && b.owner->try_free_mem(gb) && c.owner->try_free_mem(gc));
        assert(ctrl.set_global_budget(0u));
    }
    c.fail_acquire = c.fail_release = true;
    assert(hv_enable() == quarantine && a.acquired && b.acquired && c.acquired);
    assert(hv_enable() == quarantine && call(create[0], 0, 1) == quarantine);
    c.fail_acquire = c.fail_release = false;
    assert(!hv_disable() && !a.acquired && !b.acquired && !c.acquired && !hv_enable());
    assert(call(create[1], 0, 2) == invalid && call(create[2], 1, 1) == invalid);
    for (auto arg : {0u, 3u, 256u, 259u}) assert(call(create[2], 0, arg) == invalid);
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
    assert(!call(SYLE_GUEST_REAP_SLOT, 2) && !c.prepared && a.prepared && b.prepared);
    h[2] = call(create[2], 0, profile | 512u);
    assert(c.create_argument == (profile | 512u));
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
    {
        // Single-slot drain isolation: destroying C succeeds while A & B retain active/quarantined resources.
        auto &ctrl = a.owner->controller();
        struct drain_mem {
            uint64_t next_hpa{UINT64_C(0x41000000)};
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
        ::vmm::mem_grant ga{}, gb{};
        ::vmm::pt_grant pa{};
        assert(a.owner->alloc_mem(4096u, 0u, ga) && b.owner->alloc_mem(4096u, 0u, gb));
        assert(a.owner->assign_dev((0u << 8) | (7u << 3), pa));
        assert(!a.owner->try_free_mem(ga) && a.owner->has_retained_mem());
        assert(!a.owner->try_revoke_dev(pa) && a.owner->has_retained_devs());
        assert(call(SYLE_GUEST_DESTROY, h[2] + 1) == 0);
        assert(a.owner->has_retained_devs() && a.owner->has_retained_mem());
        dd.mode = ::vmm::free_rc::ok;
        dm.mode = ::vmm::free_rc::ok;
        assert(b.owner->try_free_mem(gb));
        assert(a.owner->reap_devs() && a.owner->reap_mem());
    }
    b.fail_release = true;
    assert(hv_management_exit() == quarantine && !c.acquired && b.acquired && a.acquired);
    b.fail_release = false;
    assert(!hv_management_exit() && !a.acquired && !b.acquired && !c.acquired);
    assert(hv_management_exit() == -SYLE_GUEST_EPERM);
    std::puts("VMM pool: masks, late workers, isolation, rollback and slot reuse PASS");
}
