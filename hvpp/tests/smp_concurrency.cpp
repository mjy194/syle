#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

#include "../vm/devices/vdev.hpp"
#include "../vm/exit_dispatch.hpp"

namespace {
    bool noop_mmio_commit(void *, uint64_t) {
        return true;
    }

    void test_smp_vdev_and_dispatcher() {
        hpet_device hpet{};
        hpet_delivery deliv{};
        hpet_access_guard guard{};
        hpet_init(&hpet, true);

        syle::vm_devices::vdev dev;
        syle::vm_devices::device_bindings b{};
        b.hpet = &hpet;
        b.hpet_deliv = &deliv;
        b.hpet_guard = &guard;
        assert(dev.bind(b, {}));

        struct shared_ctx {
                syle::vm_devices::vdev *dev;
                uint64_t mmio_count{};
        } sc{&dev, 0};

        vm_exit_handlers handlers{};
        handlers.ctx = &sc;
        handlers.on_mmio = [](void *raw, const vm_exit_info *info) -> vm_exit_action {
            auto &c = *static_cast<shared_ctx *>(raw);
            uint64_t val = 0;
            const auto st =
                c.dev->handle_mmio(info->guest_gpa, 8, false, val, 100, nullptr, noop_mmio_commit, info->cpu_id);
            if (st != syle::vm_devices::io_tx_status::committed || val == 0)
                return VM_EXIT_FAULT;
            ++c.mmio_count;
            return VM_EXIT_CONTINUE;
        };

        syle::exit_dispatcher dispatcher;
        assert(dispatcher.bind(handlers));

        constexpr uint32_t kCpus = 4;
        constexpr uint32_t kIters = 2000;
        std::atomic<bool> start{false};
        std::vector<std::thread> threads;
        threads.reserve(kCpus);
        for (uint32_t cpu = 0; cpu < kCpus; ++cpu) {
            threads.emplace_back([&, cpu]() {
                while (!start.load(std::memory_order_acquire)) {}
                for (uint32_t i = 0; i < kIters; ++i) {
                    const vm_exit_info info{
                        cpu, SYLE_EXIT_EPT_VIOLATION, 1, 0x1000, 4, syle::vm_devices::vdev::hpet_mmio_base, 0, 0x202};
                    const auto act = dispatcher.dispatch(info);
                    assert(act == VM_EXIT_CONTINUE);
                }
            });
        }
        start.store(true, std::memory_order_release);
        for (auto &t : threads)
            t.join();

        assert(!dev.failed() && !dispatcher.failed());
        assert(sc.mmio_count == kCpus * kIters);
    }
}  // namespace

int main() {
    test_smp_vdev_and_dispatcher();
    std::puts("P4 #4: SMP 4-CPU atomic_tx_guard serialization (vdev + exit_dispatcher) PASS");
    return 0;
}
