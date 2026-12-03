#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <type_traits>

#include "../vmm.hpp"

static_assert(!std::is_copy_constructible_v<syle::vmm>);
static_assert(!std::is_move_constructible_v<syle::vmm>);
static_assert(!std::is_copy_constructible_v<syle::hv>);
static_assert(!std::is_move_constructible_v<syle::vm>);

struct backend_data {
        syle::vmm *root{};
        bool owned{}, running{}, fail_stop{};
        unsigned releases{}, rounds{};
        bool drive_run{};
};

static int prepare(void *context, uint64_t profile) {
    auto &state = *static_cast<backend_data *>(context);
    assert(profile == SYLE_GUEST_BOOT_PROFILE && !state.owned);
    assert(state.root->disable() == -SYLE_GUEST_EBUSY);
    state.owned = true;
    return 0;
}

static int start(void *context) {
    auto &state = *static_cast<backend_data *>(context);
    assert(state.owned);
    state.running = true;
    if (state.drive_run) {
        vm_run_result result{};
        assert(state.root->run(&state, result));
        assert(result.outcome == VM_ROUND_YIELD && result.consumed == 3);
        // Returning from VM execution must preserve the enclosing control lock.
        assert(state.root->disable() == -SYLE_GUEST_EBUSY);
    }
    return 0;
}

static int stop(void *context) {
    auto &state = *static_cast<backend_data *>(context);
    assert(state.owned);
    if (state.fail_stop)
        return 1;
    state.running = false;
    return 0;
}

static int release(void *context) {
    auto &state = *static_cast<backend_data *>(context);
    assert(state.owned && !state.running);
    state.owned = false;
    state.releases++;
    return 0;
}

static const guest_backend backend{prepare, start, stop, release, nullptr, nullptr, nullptr};

static void successful_shutdown() {
    syle::vmm root(7);
    backend_data state{&root};
    assert(root.initialize(7, &backend, &state, nullptr, nullptr));
    assert(root.enable() == 0);
    int64_t old = root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(old > 0 && root.call(7, SYLE_GUEST_START, old, 0) == 0);
    state.fail_stop = true;
    assert(root.shutdown() == -SYLE_GUEST_EQUARANTINED);
    assert(state.owned && state.running && !state.releases);
    assert(root.enable() == -SYLE_GUEST_EQUARANTINED);
    state.fail_stop = false;
    assert(root.shutdown() == 0 && !state.owned && state.releases == 1);
    assert(root.initialize(7, &backend, &state, nullptr, nullptr));
    assert(root.enable() == 0);
    assert(root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) > old);
    assert(root.shutdown() == 0 && state.releases == 2);
}

struct clock_reference {
        uint64_t ns{1000};
        bool fail{};

        static bool sample(void *context, uint64_t &ns, uint64_t &epoch) noexcept {
            auto &reference = *static_cast<clock_reference *>(context);
            if (reference.fail)
                return false;
            ns = reference.ns;
            epoch = 1;
            return true;
        }
};

static void clock_lifecycle() {
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        syle::vmm root(7);
        backend_data state{&root};
        clock_reference reference;
        assert(root.initialize(7, &backend, &state, nullptr, nullptr));
        assert(root.enable() == 0);
        const auto handle = root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0 && root.bind_clock_sampler(clock_reference::sample, &reference));
        const auto &clock = root.clock();
        assert(root.call(7, SYLE_GUEST_START, handle, 0) == 0);
        reference.ns = 1500;
        if (scenario == 1 || scenario == 3)
            reference.fail = true;
        if (scenario == 3) {
            assert(root.shutdown() == -SYLE_GUEST_EQUARANTINED && state.owned && !state.running);
        } else {
            const auto stopped = root.call(7, SYLE_GUEST_STOP, handle, 0);
            if (scenario == 1)
                assert(stopped == -SYLE_GUEST_EQUARANTINED && clock.failed());
            else {
                assert(stopped == 0 && clock.paused());
                reference.ns = 4500;
                reference.fail = scenario == 2;
                const auto resumed = root.call(7, SYLE_GUEST_START, handle, 0);
                if (scenario == 2)
                    assert(resumed == -SYLE_GUEST_EQUARANTINED && !state.running);
                else {
                    uint64_t now;
                    assert(resumed == 0 && clock.now_ns(now) && now == 500);
                }
            }
        }
        assert(root.shutdown() == 0 && !state.owned && !clock.started());
        assert(!root.active_devices());
        assert(root.initialize(7, &backend, &state, nullptr, nullptr));
        assert(!root.bind_clock_sampler(clock_reference::sample, &reference));
        assert(root.enable() == 0);
        const auto next_handle = root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        reference.fail = false;
        assert(next_handle > 0 && root.bind_clock_sampler(clock_reference::sample, &reference));
        assert(root.shutdown() == 0);
    }
}

static void production_run_handoff() {
    syle::vmm root(7);
    backend_data state{&root};
    state.drive_run = true;
    assert(root.initialize(7, &backend, &state, nullptr, nullptr) && root.enable() == 0);
    const vm_run_ops ops{&state,
                         nullptr,
                         {[](void *ctx, uint64_t, uint64_t *used) {
                             auto &f = *static_cast<backend_data *>(ctx);
                             assert(f.root->disable() == -SYLE_GUEST_EBUSY);
                             ++f.rounds;
                             *used = 1;
                             return VM_ROUND_CONTINUE;
                         }},
                         0};
    assert(root.bind_execution(ops, 3));
    const auto handle = root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0 && root.create_devices());
    assert(root.call(7, SYLE_GUEST_START, handle, 0) == 0 && state.rounds == 3);
    assert(root.call(7, SYLE_GUEST_STEP, handle, 0) == 0 && state.rounds == 6);
    assert(root.call(7, SYLE_GUEST_STOP, handle, 0) == 0);
    assert(root.shutdown() == 0);
}

static void failed_shutdown_cannot_destroy() {
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        struct rlimit no_core{0, 0};
        if (setrlimit(RLIMIT_CORE, &no_core))
            _exit(2);
        {
            syle::vmm root(7);
            backend_data state{&root};
            assert(root.initialize(7, &backend, &state, nullptr, nullptr));
            assert(root.enable() == 0);
            int64_t handle = root.call(7, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
            assert(handle > 0 && root.call(7, SYLE_GUEST_START, handle, 0) == 0);
            state.fail_stop = true;
            assert(root.shutdown() == -SYLE_GUEST_EQUARANTINED);
        }
        _exit(3);  // A destructor must not return after forgetting owned resources.
    }
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGILL);
}

int main() {
    successful_shutdown();
    production_run_handoff();
    clock_lifecycle();
    failed_shutdown_cannot_destroy();
    std::puts(
        "C++ management owner: stable lifetime, failed close retention, generations and destructor fail-stop PASS");
    return 0;
}
