#include <cassert>
#include <cstdio>

#include "../vm/devices/hpet.h"
#include "../vm/devices/vdev.hpp"
#include "../vm/exit_dispatch.hpp"
#include "../vmm.hpp"

namespace {
    struct mock_clock {
            uint64_t ns{1000};
    };

    bool sample_ns(void *ctx, uint64_t *out) {
        *out = static_cast<mock_clock *>(ctx)->ns;
        return true;
    }

    int stub_prepare(void *, uint64_t) {
        return 0;
    }

    int stub_start(void *) {
        return 0;
    }

    int stub_stop(void *) {
        return 0;
    }

    int stub_release(void *) {
        return 0;
    }

    int stub_acq(void *) {
        return 0;
    }

    int stub_rel(void *) {
        return 0;
    }

    bool stub_commit_mmio(void *ctx, uint64_t val) {
        *static_cast<uint64_t *>(ctx) = val;
        return true;
    }

    syle::vm_devices::vdev *make_vdev(void *storage, size_t cap, const syle_vm_device_bindings &devs,
                                      const syle_vm_irq_sink *) noexcept {
        using syle::vm_devices::vdev;
        if (cap < sizeof(vdev))
            return nullptr;
        auto *d = ::new (storage) vdev();
        syle::vm_devices::device_bindings b{};
        b.hpet = devs.hpet;
        b.hpet_deliv = devs.hpet_deliv;
        b.hpet_guard = devs.hpet_guard;
        if (!d->bind(b, {})) {
            d->~vdev();
            return nullptr;
        }
        return d;
    }

    void destroy_vdev(syle::vm_devices::vdev *d) noexcept {
        if (d) {
            (void)d->quiesce();
            d->~vdev();
        }
    }

    void test_vmm_gate_and_closed_loop_ownership() {
        static const guest_backend backend{stub_prepare, stub_start, stub_stop, stub_release,
                                           nullptr,      nullptr,    nullptr};
        static const hv_instance_resources res{stub_acq, stub_rel};
        int ctx_a = 1, ctx_b = 2;

        // Two completely independent VMM instances (proves zero static mutable globals)
        syle::vmm a, b;
        mock_clock ca{1000}, cb{9000};

        // #3 Gate check: EMPTY phase rejects clock/device/lane binding
        syle_vm_device_bindings empty_b{};
        assert(!a.bind_clock(&ca, sample_ns));
        assert(!a.bind_devices(empty_b, nullptr, make_vdev, destroy_vdev));
        assert(a.active_devices() == nullptr);

        assert(a.initialize(1, &backend, &ctx_a, &res, &ctx_a));
        assert(b.initialize(1, &backend, &ctx_b, &res, &ctx_b));

        // DISABLED phase still rejects VM clock/device binding
        assert(!a.bind_clock(&ca, sample_ns));
        assert(!a.bind_devices(empty_b, nullptr, make_vdev, destroy_vdev));

        assert(a.enable() == 0 && b.enable() == 0);
        // ENABLED but EMPTY VM still rejects clock/device binding
        assert(!a.bind_clock(&ca, sample_ns));
        assert(!a.bind_devices(empty_b, nullptr, make_vdev, destroy_vdev));

        const int64_t ha = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        const int64_t hb = b.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(ha > 0 && hb > 0);

        // Bind independent clocks & owned vdevs to VMM a and VMM b
        assert(a.bind_clock(&ca, sample_ns) && b.bind_clock(&cb, sample_ns));
        ca.ns = 1250;
        cb.ns = 9750;
        uint64_t na = 0, nb = 0;
        assert(a.clock_now_ns(na) && na == 250);
        assert(b.clock_now_ns(nb) && nb == 750);

        hpet_device ha_hpet{}, hb_hpet{};
        hpet_delivery ha_d{}, hb_d{};
        hpet_access_guard ha_g{}, hb_g{};
        hpet_init(&ha_hpet, true);
        hpet_init(&hb_hpet, true);
        syle_vm_device_bindings ba{}, bb{};
        ba.hpet = &ha_hpet;
        ba.hpet_deliv = &ha_d;
        ba.hpet_guard = &ha_g;
        bb.hpet = &hb_hpet;
        bb.hpet_deliv = &hb_d;
        bb.hpet_guard = &hb_g;
        assert(a.bind_devices(ba, nullptr, make_vdev, destroy_vdev));
        assert(b.bind_devices(bb, nullptr, make_vdev, destroy_vdev));
        assert(a.active_devices() != nullptr && b.active_devices() != nullptr);
        assert(a.active_devices() != b.active_devices());

        // #2 Forward execution chain on VM 'a': step_exits -> scheduler -> exit_dispatcher -> vdev -> hpet
        struct forward_state {
                syle::vmm *owner;
                uint64_t last_mmio_val{};
                unsigned mmio_exits{};
                unsigned pause_exits{};
        } fs{&a, 0, 0, 0};

        vm_exit_handlers handlers{};
        handlers.ctx = &fs;
        handlers.on_mmio = [](void *raw, const vm_exit_info *info) -> vm_exit_action {
            auto &st = *static_cast<forward_state *>(raw);
            uint64_t val = 0;
            uint64_t committed = 0;
            const auto r = st.owner->active_devices()->handle_mmio(info->guest_gpa, 8, false, val, 100, &committed,
                                                                   stub_commit_mmio, info->cpu_id);
            if (r != syle::vm_devices::io_tx_status::committed || val == 0 || committed != val)
                return VM_EXIT_FAULT;
            st.last_mmio_val = val;
            ++st.mmio_exits;
            return VM_EXIT_CONTINUE;
        };
        handlers.on_pause = [](void *raw, const vm_exit_info *) -> vm_exit_action {
            ++static_cast<forward_state *>(raw)->pause_exits;
            return VM_EXIT_PAUSE_BACKOFF;
        };
        assert(a.bind_exit_handlers(handlers));

        auto runnable = [](void *, uint32_t id) noexcept {
            return id < 2;
        };
        auto fetch_exit = [](void *raw, uint32_t cpu_id, vm_exit_info &out) noexcept {
            auto &st = *static_cast<forward_state *>(raw);
            out.cpu_id = cpu_id;
            if (cpu_id == 0 && st.pause_exits == 0) {
                out.reason = SYLE_EXIT_PAUSE;
            } else {
                out.reason = SYLE_EXIT_EPT_VIOLATION;
                out.guest_gpa = syle::vm_devices::vdev::hpet_mmio_base;
            }
            return true;
        };
        const auto run_res = a.step_exits(3, 2, runnable, fetch_exit, &fs);
        assert(run_res.outcome == VM_ROUND_YIELD && run_res.consumed == 3);
        assert(fs.pause_exits == 1 && fs.mmio_exits == 2 && fs.last_mmio_val != 0);

        // #1 Closed-loop teardown: destroy WITHOUT calling unbind_devices(); VM destructor must not trap!
        assert(a.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(ha), 0) == 0);
        assert(b.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(hb), 0) == 0);
        assert(a.active_devices() == nullptr && b.active_devices() == nullptr);
        assert(a.exit_manager() == 0 && b.exit_manager() == 0);
    }
}  // namespace

int main() {
    test_vmm_gate_and_closed_loop_ownership();
    std::puts("P4 Arch: closed-loop ownership, VMM gate enforcement, and forward step_exits chain PASS");
    return 0;
}
