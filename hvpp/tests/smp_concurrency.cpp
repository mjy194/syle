#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

#include "../support/runtime_gate.hpp"
#include "../vm/devices/vdev.hpp"
#include "../vm/exit_dispatch.hpp"
#include "../vm/vm.hpp"

namespace {
    void test_device_publication() {
        syle::vm machine;
        std::atomic<bool> done{false};
        std::atomic<unsigned> observed{0};
        std::thread reader([&] {
            while (!done.load()) {
                const auto handle = machine.runtime_handle();
                if (!machine.acquire_runtime(handle.generation))
                    continue;
                auto *devices = machine.devices();
                assert(devices);
                assert(!devices->state().disk_attached && !devices->state().block_work.active);
                assert(machine.runtime_handle().generation == handle.generation);
                ++observed;
                machine.release_runtime();
            }
        });
        assert(machine.create_devices());
        while (!observed.load())
            std::this_thread::yield();
        for (unsigned n = 0; n < 500; ++n) {
            const auto old = machine.runtime_handle();
            while (!machine.unbind_devices())
                std::this_thread::yield();
            assert(!machine.devices());
            assert(machine.create_devices());
            assert(!machine.acquire_runtime(old.generation));
        }
        done.store(true);
        reader.join();
        assert(machine.unbind_devices());
    }

    void test_memory_unbind_borrow_gate() {
        static constexpr syle::hv::mmu_ops stub_ops{
            .ready = [](const void *) noexcept -> bool { return true; },
            .failed = [](const void *) noexcept -> bool { return false; },
            .closed = [](const void *) noexcept -> bool { return true; },
            .root_pa = [](const void *) noexcept -> uint64_t { return 0x1000; },
        };
        syle::vm guest;
        const syle::hv::mmu mmu{&guest, &stub_ops};
        assert(guest.bind_memory(mmu, &guest));
        assert(guest.memory() != nullptr && guest.memory()->closed());
        assert(guest.create_devices() != nullptr);
        assert(!guest.bind_memory(mmu, &guest));
        const auto handle = guest.runtime_handle();
        assert(guest.acquire_runtime(handle.generation));
        // Even with vmem mappings closed, unbind_memory must fail while a runtime borrow is held.
        assert(!guest.unbind_memory());
        assert(guest.memory() != nullptr);
        guest.release_runtime();
        // Once the borrow is drained, unbind_memory succeeds.
        assert(guest.unbind_memory());
        assert(guest.memory() == nullptr);
        assert(guest.unbind_devices());
    }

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
                c.dev->handle_mmio(info->guest_gpa, 8, false, val, 100, nullptr, noop_mmio_commit, info->owner_cpu);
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
                    const vm_exit_info info{0,   SYLE_EXIT_EPT_VIOLATION,
                                            1,   0x1000,
                                            4,   syle::vm_devices::vdev::hpet_mmio_base,
                                            0,   0x202,
                                            0,   0,
                                            cpu, 0,
                                            0};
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
    syle::detail::runtime_gate gate;
    assert(gate.open());
    const auto generation = gate.generation();
    std::atomic<bool> held{false}, leave{false};
    std::thread borrower([&] {
        assert(gate.acquire(generation));
        held.store(true);
        while (!leave.load())
            std::this_thread::yield();
        gate.release();
    });
    while (!held.load())
        std::this_thread::yield();
    assert(!gate.close());
    assert(!gate.acquire(generation));
    assert(!gate.open());
    leave.store(true);
    borrower.join();
    assert(gate.close());
    assert(gate.open());
    assert(!gate.acquire(generation));
    assert(gate.acquire(gate.generation()));
    gate.release();
    assert(gate.close());
    assert(gate.open());
    std::atomic<bool> observed{false}, done{false};
    std::thread observer([&] {
        while (!done.load()) {
            const auto token = gate.generation();
            if (gate.acquire(token)) {
                assert(gate.generation() == token);
                observed.store(true);
                gate.release();
            }
        }
    });
    while (!observed.load())
        std::this_thread::yield();
    for (unsigned i = 0; i < 500; ++i) {
        const auto old = gate.generation();
        while (!gate.close())
            std::this_thread::yield();
        assert(gate.open() && gate.generation() == old + 1);
        assert(!gate.acquire(old));
    }
    done.store(true);
    observer.join();
    assert(gate.close());
    test_device_publication();
    test_memory_unbind_borrow_gate();
    test_smp_vdev_and_dispatcher();
    std::puts("P4 #4: SMP 4-CPU atomic_tx_guard serialization (vdev + exit_dispatcher) PASS");
    return 0;
}
