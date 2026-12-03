#include <cassert>
#include <cstdio>
#include <initializer_list>

#include "../hv/hv.hpp"
#include "../vm/devices/vdev.hpp"
#include "../vm/vm.hpp"

namespace {

    struct sched_fixture {
            bool runnable[4]{true, true, false, false};
            uint32_t runs[4]{};
            uint32_t order[16]{};
            uint32_t order_len{};
            uint32_t pause_on_cpu{UINT32_MAX};
            uint32_t stop_at_slice{UINT32_MAX};
            syle::slice_outcome stop_outcome{syle::slice_outcome::powered_off};
    };

    bool is_runnable(void *ctx, uint32_t id) noexcept {
        return static_cast<sched_fixture *>(ctx)->runnable[id];
    }

    syle::slice_outcome run_slice(void *ctx, uint32_t id) noexcept {
        auto *f = static_cast<sched_fixture *>(ctx);
        ++f->runs[id];
        if (f->order_len < 16)
            f->order[f->order_len++] = id;
        if (f->order_len == f->stop_at_slice)
            return f->stop_outcome;
        if (id == f->pause_on_cpu) {
            f->pause_on_cpu = UINT32_MAX;
            return syle::slice_outcome::pause_spin;
        }
        return syle::slice_outcome::continue_run;
    }

    void test_vm_step_and_scheduler() {
        syle::vm machine;
        sched_fixture f{};

        // 1. Round-robin across vCPU 0 and vCPU 1
        auto r = machine.step(4, 4, is_runnable, run_slice, &f);
        assert(r.outcome == VM_ROUND_YIELD && r.consumed == 4);
        assert(f.runs[0] == 2 && f.runs[1] == 2 && f.runs[2] == 0);
        assert(f.order[0] == 0 && f.order[1] == 1 && f.order[2] == 0 && f.order[3] == 1);

        // 2. PAUSE spin on vCPU 0 defers it once so vCPU 1 runs twice consecutively
        f = {};
        f.pause_on_cpu = 0;
        machine.scheduler().reset();
        r = machine.step(3, 2, is_runnable, run_slice, &f);
        assert(r.outcome == VM_ROUND_YIELD && r.consumed == 3);
        assert(f.order[0] == 0 && f.order[1] == 1 && f.order[2] == 1);

        // 3. Powered-off stops bounded step early
        f = {};
        f.stop_at_slice = 2;
        f.stop_outcome = syle::slice_outcome::powered_off;
        r = machine.step(10, 2, is_runnable, run_slice, &f);
        assert(r.outcome == VM_ROUND_POWER_OFF && r.consumed == 2);

        // 4. All vCPUs halted -> idle with 0 slices
        f = {};
        f.runnable[0] = f.runnable[1] = false;
        r = machine.step(10, 2, is_runnable, run_slice, &f);
        assert(r.outcome == VM_ROUND_IDLE && r.consumed == 0);
    }

    struct reentry_fixture {
            syle::vm *machine;
            unsigned slices{};
            bool during_pick{};

            static bool runnable(void *ctx, uint32_t) noexcept {
                auto &f = *static_cast<reentry_fixture *>(ctx);
                if (f.during_pick)
                    reenter(f);
                return true;
            }

            static syle::slice_outcome run(void *ctx, uint32_t) noexcept {
                auto &f = *static_cast<reentry_fixture *>(ctx);
                ++f.slices;
                reenter(f);
                return syle::slice_outcome::continue_run;
            }

            static void reenter(reentry_fixture &f) noexcept {
                const auto inner = f.machine->step(1, 1, runnable, run, &f);
                assert(inner.outcome == VM_ROUND_FAILED && !inner.consumed);
            }
    };

    void test_step_failures() {
        for (bool pick : {false, true}) {
            syle::vm vm;
            reentry_fixture f{&vm, 0, pick};
            const auto result = vm.step(10, 1, reentry_fixture::runnable, reentry_fixture::run, &f);
            assert(result.outcome == VM_ROUND_FAILED && f.slices == unsigned(!pick));
            assert(vm.step(1, 1, reentry_fixture::runnable, reentry_fixture::run, &f).outcome == VM_ROUND_FAILED);
        }
        syle::vm vm;
        sched_fixture f;
        auto bad = [](void *, uint32_t) noexcept {
            return static_cast<syle::slice_outcome>(255);
        };
        assert(vm.step(1, 1, is_runnable, bad, &f).outcome == VM_ROUND_FAILED);
        assert(vm.step(1, 1, is_runnable, run_slice, &f).outcome == VM_ROUND_FAILED);
    }

    void test_hpet_delivery_failures() {
        for (bool reenter : {false, true}) {
            hpet_device timer{};
            hpet_delivery receipt{};
            hpet_access_guard access{};
            hpet_init(&timer, true);
            uint64_t value = 4;
            assert(hpet_access(&timer, 0, 0x100, 4, true, &value));
            value = 100;
            assert(hpet_access(&timer, 0, 0x108, 4, true, &value));
            value = 1;
            assert(hpet_access(&timer, 0, 0x10, 4, true, &value));
            syle::vm_devices::vdev dev;
            syle::vm_devices::device_bindings bindings{};
            bindings.hpet = &timer;
            bindings.hpet_deliv = &receipt;
            bindings.hpet_guard = &access;

            struct callback {
                    syle::vm_devices::vdev *dev;
                    unsigned calls;
            } state{&dev, 0};

            syle::vm_devices::irq_sink sink{};
            if (reenter) {
                sink.ctx = &state;
                sink.raise_irq = [](void *ctx, uint32_t, bool) noexcept {
                    auto &f = *static_cast<callback *>(ctx);
                    ++f.calls;
                    assert(!f.dev->poll(100, 100));
                };
            }
            assert(dev.bind(bindings, sink));
            assert(!dev.poll(100, 100) && dev.failed() && receipt.failed && receipt.pending);
            const auto calls = state.calls;
            assert(!dev.poll(101, 101) && state.calls == calls);
        }
    }

    struct run_fixture {
            syle::vm *vm{};
            unsigned begin_count{}, rounds{};
            uint64_t charge{1};
            bool reenter{}, no_progress{}, fail_begin{};
            vm_round_outcome outcome{VM_ROUND_CONTINUE};

            static bool begin(void *raw) {
                auto &f = *static_cast<run_fixture *>(raw);
                ++f.begin_count;
                return !f.fail_begin;
            }

            static vm_round_outcome round(void *raw, uint64_t, uint64_t *used) {
                auto &f = *static_cast<run_fixture *>(raw);
                ++f.rounds;
                if (f.reenter) {
                    assert(f.vm->run().outcome == VM_ROUND_FAILED);
                }
                *used = f.no_progress ? 0 : f.charge;
                return f.outcome;
            }
    };

    void test_vm_run() {
        for (unsigned scenario = 0; scenario < 7; ++scenario) {
            syle::vm vm;
            run_fixture f;
            f.vm = &vm;
            f.charge = scenario == 1 ? 4 : 1;
            f.no_progress = scenario == 2;
            f.reenter = scenario == 3;
            f.fail_begin = scenario == 4;
            f.outcome = scenario == 5 ? VM_ROUND_RESET : scenario == 6 ? VM_ROUND_POWER_OFF : VM_ROUND_CONTINUE;
            const vm_run_ops ops{&f, run_fixture::begin, run_fixture::round, scenario == 1 ? 3u : 0u};
            assert(vm.bind_execution(ops, 3));
            const auto result = vm.run();
            assert(f.begin_count == 1);
            if (scenario >= 2 && scenario <= 4) {
                assert(result.outcome == VM_ROUND_FAILED);
                assert(vm.run().outcome == VM_ROUND_FAILED && f.begin_count == 1);
            } else {
                assert(result.outcome == (scenario == 5   ? VM_ROUND_RESET
                                          : scenario == 6 ? VM_ROUND_POWER_OFF
                                                          : VM_ROUND_YIELD));
                assert(result.consumed == (scenario == 1 ? 4u : scenario >= 5 ? 1u : 3u));
            }
        }
        syle::vm vm;
        run_fixture f;
        f.vm = &vm;
        f.charge = 5;
        const vm_run_ops ops{&f, nullptr, run_fixture::round, 1};
        assert(vm.bind_execution(ops, 3));
        assert(vm.run().outcome == VM_ROUND_FAILED);  // exceeds completion allowance
    }

    struct mmio_commit_ctx {
            unsigned commits{};
            bool fail{};
    };

    bool mmio_commit(void *ctx, uint64_t) {
        auto *c = static_cast<mmio_commit_ctx *>(ctx);
        ++c->commits;
        return !c->fail;
    }

    void test_vdev_hpet_mmio() {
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

        // Read HPET general capabilities register (offset 0x00, 64-bit)
        mmio_commit_ctx mc{};
        uint64_t val = 0;
        auto st = dev.handle_mmio(syle::vm_devices::vdev::hpet_mmio_base, 8, false, val, 100, &mc, mmio_commit);
        assert(st == syle::vm_devices::io_tx_status::committed && mc.commits == 1 && val != 0 && !dev.failed());

        // Unmapped MMIO address -> rejected without failure
        st = dev.handle_mmio(0xfee00000ULL, 4, false, val, 100, &mc, mmio_commit);
        assert(st == syle::vm_devices::io_tx_status::rejected && mc.commits == 1 && !dev.failed());

        // Failed hardware commit -> fatal and sticky failed
        mc.fail = true;
        val = 1;
        st = dev.handle_mmio(syle::vm_devices::vdev::hpet_mmio_base + 0x10, 8, true, val, 200, &mc, mmio_commit);
        assert(st == syle::vm_devices::io_tx_status::fatal && dev.failed());
    }

    bool stub_bind(void *, syle::host_lane_id, uint64_t, uint64_t) noexcept {
        return true;
    }

    bool stub_rel(void *, syle::host_lane_id, uint64_t, uint64_t) noexcept {
        return true;
    }

    bool stub_rd(void *, syle::host_lane_id, uint32_t, uint64_t *out) noexcept {
        if (out)
            *out = 42;
        return true;
    }

    bool stub_wr(void *, syle::host_lane_id, uint32_t, uint64_t) noexcept {
        return true;
    }

    void test_hv_host_lane_pool() {
        syle::hv hypervisor;
        assert(!hypervisor.lanes().bound());
        syle::host_lane_ops ops{};
        ops.bind_vmcs = stub_bind;
        ops.release_vmcs = stub_rel;
        ops.read = stub_rd;
        ops.write = stub_wr;
        assert(hypervisor.lanes().bind(4, ops));
        assert(!hypervisor.lanes().bind(2, ops));
        assert(hypervisor.lanes().bound() && hypervisor.lanes().has_lifecycle() &&
               hypervisor.lanes().lane_count() == 4);
        uint64_t v = 0;
        assert(hypervisor.lanes().read(0, 0x681e, v) && v == 42);
        hypervisor.lanes().reset();
        assert(!hypervisor.lanes().bound());
        unsigned reads = 0;
        const syle_host_lane_access access{&reads,
                                           [](void *ctx, uint32_t, uint32_t, uint64_t *out) {
                                               ++*static_cast<unsigned *>(ctx);
                                               *out = 99;
                                               return false;
                                           },
                                           [](void *, uint32_t, uint32_t, uint64_t) {
                                               return true;
                                           }};
        assert(hypervisor.lanes().bind_access(2, access) && !hypervisor.lanes().has_lifecycle());
        uint64_t value = 7;
        assert(!hypervisor.lanes().read(0, 0x681e, value) && value == 7 && reads == 1);
        assert(!hypervisor.lanes().read(2, 0x681e, value) && value == 7 && reads == 1);
        assert(hypervisor.lanes().write(1, 0x681e, 123) && !hypervisor.lanes().write(2, 0x681e, 123));
        hypervisor.lanes().reset();
    }

}  // namespace

int main() {
    test_vm_step_and_scheduler();
    test_vm_run();
    test_step_failures();
    test_hpet_delivery_failures();
    test_vdev_hpet_mmio();
    test_hv_host_lane_pool();
    std::puts("P2: vm::step scheduler, vdev HPET MMIO retirement, and hv host_lane_pool PASS");
    return 0;
}
