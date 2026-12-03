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
        unsigned releases{};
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
    failed_shutdown_cannot_destroy();
    std::puts(
        "C++ management owner: stable lifetime, failed close retention, generations and destructor fail-stop PASS");
    return 0;
}
