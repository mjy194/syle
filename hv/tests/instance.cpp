#include "../../hvpp/vmm.hpp"
#include "../core/instance.h"
#include "../../include/syle/hv.h"

#include <cassert>
#include <cstdio>

namespace {

    struct backend_state {
        syle::vmm *vmm{};
        bool allocated{};
        bool running{};
        bool fail_prepare{};
        bool fail_stop{};
        bool fail_release{};
        unsigned prepares{};
        unsigned stops{};
        unsigned releases{};
    };

    int prepare(void *context, uint64_t profile) {
        auto *state = static_cast<backend_state *>(context);
        assert(profile == SYLE_GUEST_BOOT_PROFILE && !state->allocated);
        assert(state->vmm->disable() == -SYLE_GUEST_EBUSY);
        state->allocated = true;
        ++state->prepares;
        return state->fail_prepare ? 1 : 0;
    }

    int start(void *context) {
        auto *state = static_cast<backend_state *>(context);
        assert(state->allocated);
        state->running = true;
        return 0;
    }

    int stop(void *context) {
        auto *state = static_cast<backend_state *>(context);
        ++state->stops;
        assert(state->vmm->enable() == -SYLE_GUEST_EBUSY);
        if (state->fail_stop)
            return 1;
        state->running = false;
        return 0;
    }

    int release(void *context) {
        auto *state = static_cast<backend_state *>(context);
        ++state->releases;
        assert(!state->running);
        if (state->fail_release)
            return 1;
        state->allocated = false;
        return 0;
    }

    constexpr guest_backend backend{prepare, start, stop, release, nullptr, nullptr, nullptr};

    int64_t create(syle::vmm &instance, uint64_t owner) {
        return instance.call(owner, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    }

    struct host_resources {
        syle::vmm *vmm{};
        backend_state *vm{};
        bool allocated{};
        bool fail_acquire{};
        bool fail_release{};
        unsigned acquires{};
        unsigned releases{};
    };

    void resource_reentry(host_resources *s) {
        assert(s->vmm->enable() == -SYLE_GUEST_EBUSY);
        assert(s->vmm->disable() == -SYLE_GUEST_EBUSY);
        assert(s->vmm->shutdown() == -SYLE_GUEST_EBUSY);
        assert(create(*s->vmm, 17) == -SYLE_GUEST_EBUSY);
    }

    int acquire_resources(void *context) {
        auto *s = static_cast<host_resources *>(context);
        resource_reentry(s);
        assert(!s->allocated);
        s->allocated = true;
        ++s->acquires;
        return s->fail_acquire ? 1 : 0;
    }

    int release_resources(void *context) {
        auto *s = static_cast<host_resources *>(context);
        resource_reentry(s);
        assert(!s->vm->allocated && !s->vm->running && s->allocated);
        ++s->releases;
        if (s->fail_release)
            return 1;
        s->allocated = false;
        return 0;
    }

    void test_resources() {
        syle::vmm instance{17};
        backend_state vm{};
        vm.vmm = &instance;
        host_resources host{};
        host.vmm = &instance;
        host.vm = &vm;
        constexpr hv_instance_resources resources{acquire_resources, release_resources};
        constexpr hv_instance_resources incomplete{acquire_resources, nullptr};

        assert(!instance.initialize(17, &backend, &vm, &incomplete, &host));
        assert(instance.initialize(17, &backend, &vm, &resources, &host));
        assert(instance.enable() == 0 && host.acquires == 1);
        assert(instance.enable() == 0 && host.acquires == 1);

        const int64_t handle = create(instance, 17);
        assert(handle > 0);
        assert(instance.call(17, SYLE_GUEST_DESTROY, static_cast<uint64_t>(handle), 0) == 0);
        assert(host.allocated && !host.releases && !vm.allocated);

        const int64_t next = create(instance, 17);
        assert(next > handle && host.acquires == 1);
        assert(instance.call(17, SYLE_GUEST_START, static_cast<uint64_t>(next), 0) == 0);

        vm.fail_stop = true;
        assert(instance.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(vm.running && host.allocated && !host.releases);

        vm.fail_stop = false;
        vm.fail_release = true;
        assert(instance.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(vm.allocated && host.allocated && !host.releases);

        vm.fail_release = false;
        host.fail_release = true;
        assert(instance.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(!vm.allocated && host.allocated);
        const unsigned vm_releases = vm.releases;
        assert(create(instance, 17) == -SYLE_GUEST_EQUARANTINED);
        assert(instance.enable() == -SYLE_GUEST_EQUARANTINED);

        host.fail_release = false;
        assert(instance.disable() == 0 && !host.allocated);
        assert(vm.releases == vm_releases && host.releases == 2);
        assert(instance.disable() == 0 && host.releases == 2);

        // Partial instance acquisition needs cleanup even when no VM existed.
        host.fail_acquire = true;
        assert(instance.enable() == -SYLE_GUEST_EQUARANTINED);
        assert(host.allocated);
        assert(instance.shutdown() == 0 && !host.allocated);

        assert(instance.initialize(17, &backend, &vm, &resources, &host));
        host.fail_acquire = false;
        assert(instance.enable() == 0);
        assert(create(instance, 17) > handle);
        assert(instance.shutdown() == 0 && !host.allocated);
    }

}  // namespace

int main() {
    test_resources();
    {
        syle::vmm a{7};
        syle::vmm b{8};
        backend_state first{};
        first.vmm = &a;
        backend_state second{};
        second.vmm = &b;

        assert(a.enable() == -SYLE_GUEST_ENOTSUP);
        assert(a.initialize(7, &backend, &first, nullptr, nullptr));
        assert(create(a, 7) == -SYLE_GUEST_ENOTSUP);
        assert(a.enable() == 0 && a.enable() == 0);

        const int64_t old = create(a, 7);
        assert(old > 0 && first.allocated);
        assert(!a.initialize(8, &backend, &second, nullptr, nullptr));
        assert(create(a, 8) == -SYLE_GUEST_EPERM);
        assert(a.call(7, SYLE_GUEST_START, static_cast<uint64_t>(old), 0) == 0);

        assert(b.initialize(8, &backend, &second, nullptr, nullptr));
        assert(b.enable() == 0 && create(b, 8) > 0);

        first.fail_stop = true;
        assert(a.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(first.allocated && first.running && second.allocated);
        assert(a.enable() == -SYLE_GUEST_EQUARANTINED);
        assert(create(a, 7) == -SYLE_GUEST_EQUARANTINED);
        assert(!a.initialize(7, &backend, &first, nullptr, nullptr));

        first.fail_stop = false;
        first.fail_release = true;
        assert(a.shutdown() == -SYLE_GUEST_EQUARANTINED);
        assert(first.allocated && !first.running);

        first.fail_release = false;
        assert(a.disable() == 0 && !first.allocated);
        const unsigned releases = first.releases;
        assert(a.disable() == 0 && first.releases == releases);
        assert(a.enable() == 0);

        const int64_t next = create(a, 7);
        assert(next > old);
        assert(a.call(7, SYLE_GUEST_START, static_cast<uint64_t>(old), 0) == -SYLE_GUEST_ENOENT);
        assert(a.shutdown() == 0);

        assert(a.initialize(9, &backend, &first, nullptr, nullptr));
        assert(a.enable() == 0 && create(a, 9) > next);
        assert(a.shutdown() == 0);

        assert(a.initialize(9, &backend, &first, nullptr, nullptr));
        assert(a.enable() == 0);
        first.fail_prepare = true;
        first.fail_stop = true;
        assert(create(a, 9) == -SYLE_GUEST_EQUARANTINED && first.allocated);
        assert(a.shutdown() == -SYLE_GUEST_EQUARANTINED);
        first.fail_stop = false;
        assert(a.shutdown() == 0 && !first.allocated);
        assert(b.shutdown() == 0 && !second.allocated);
    }

    // Management requests can precede backend registration.
    backend_state mgmt{};
    mgmt.vmm = nullptr;
    const auto mgmt_prepare = [](void *ctx, uint64_t profile) -> int {
        auto *s = static_cast<backend_state *>(ctx);
        assert(profile == SYLE_GUEST_BOOT_PROFILE && !s->allocated);
        s->allocated = true;
        return 0;
    };
    const auto mgmt_start = [](void *ctx) -> int {
        static_cast<backend_state *>(ctx)->running = true;
        return 0;
    };
    const auto mgmt_stop = [](void *ctx) -> int {
        static_cast<backend_state *>(ctx)->running = false;
        return 0;
    };
    const auto mgmt_release = [](void *ctx) -> int {
        static_cast<backend_state *>(ctx)->allocated = false;
        return 0;
    };
    const guest_backend mgmt_backend{mgmt_prepare, mgmt_start, mgmt_stop, mgmt_release, nullptr, nullptr, nullptr};

    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_ENOTSUP);
    assert(hv_management_bind(&mgmt_backend, &mgmt));
    assert(hv_management_call(SYLE_GUEST_REAP, 0, 0) == 0);
    assert(hv_disable() == 0 && hv_enable() == 0);
    assert(hv_management_exit() == 0);
    assert(!hv_management_bind(&mgmt_backend, &mgmt));

    std::puts("HV instance (C++20 syle::vmm): independent host resources, ordered teardown, acquisition/VM/host failure retention, isolation, generations and reentry PASS");
    return 0;
}
