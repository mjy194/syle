#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/cpu_native.h"
#include "../vm/devices/hpet.h"
#include "../vm/devices/vdev.hpp"
#include "../vm/exit_dispatch.h"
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

    struct cpu_fixture {
            lvs_state bank{};
            lvn_context native{};
            fbd_bank debug{};
            vcpu_gp_event gp{};
            vcpu_debug_pf pf{};
            struct vcpu_event_commit event{};
            lvs_ops ops{};
            unsigned id{}, entries{};
            bool publish{true};
    };

    bool save(void *, uint8_t *out) {
        std::memset(out, 0, sizeof(lvs_image::fx));
        return true;
    }

    bool load(void *, const uint8_t *) {
        return true;
    }

    bool read(void *, uint32_t, uint64_t *out) {
        *out = 0;
        return true;
    }

    bool write(void *, uint32_t, uint64_t) {
        return true;
    }

    bool enter(void *raw) {
        auto &f = *static_cast<cpu_fixture *>(raw);
        const auto reason = f.id == 0 && f.entries == 0 ? SYLE_EXIT_PAUSE : SYLE_EXIT_EPT_VIOLATION;
        ++f.entries;
        if (f.publish)
            f.native.exit = {0x1000 + f.id * 0x1000,
                             0x2000,
                             0x202,
                             0,
                             syle::vm_devices::vdev::hpet_mmio_base,
                             0,
                             static_cast<uint32_t>(reason),
                             0,
                             CPU_EXIT_BASIC | CPU_EXIT_GPA | CPU_EXIT_EVENTS,
                             0,
                             0};
        return true;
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
        assert(!a.bind_devices(empty_b, nullptr));
        assert(a.active_devices() == nullptr);

        assert(a.initialize(1, &backend, &ctx_a, &res, &ctx_a));
        assert(b.initialize(1, &backend, &ctx_b, &res, &ctx_b));

        // DISABLED phase still rejects VM clock/device binding
        assert(!a.bind_clock(&ca, sample_ns));
        assert(!a.bind_devices(empty_b, nullptr));

        assert(a.enable() == 0 && b.enable() == 0);
        // ENABLED but EMPTY VM still rejects clock/device binding
        assert(!a.bind_clock(&ca, sample_ns));
        assert(!a.bind_devices(empty_b, nullptr));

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

        auto *bank_a = a.create_devices();
        auto *bank_b = b.create_devices();
        assert(bank_a && bank_b && bank_a != bank_b);
        assert(bank_a == &a.active_devices()->state());
        assert(bank_b == &b.active_devices()->state());
        assert(!a.create_devices());
        hpet_init(&bank_a->hpet, true);
        hpet_init(&bank_b->hpet, true);
        lpic_init(&bank_a->pic);
        lpic_init(&bank_b->pic);
        assert(lpd_init(&bank_a->legacy, 1));
        assert(lpd_init(&bank_b->legacy, 2));
        bank_a->hpet.count = 17;
        bank_a->pci.pci.address = 0x80001810;
        bank_a->rtc.epoch = 7;
        bank_a->rtc_access.failed = true;
        bank_a->console.bar = 0xc000;
        bank_a->post.last = 0xab;
        bank_a->ps2.key_pending = true;
        bank_a->ioapic.destination[3] = 5;
        bank_a->firmware_config.stream.cursor = 21;
        bank_a->firmware_config.graphics.active = true;
        assert(!bank_b->pci.pci.address && !bank_b->rtc.epoch && !bank_b->rtc_access.failed);
        assert(!bank_b->console.bar && !bank_b->post.last && !bank_b->ps2.key_pending);
        assert(!bank_b->ioapic.destination[3]);
        assert(!bank_b->firmware_config.stream.cursor && !bank_b->firmware_config.graphics.active);
        assert(bank_b->hpet.count == 0);
        assert(a.active_devices() != nullptr && b.active_devices() != nullptr);
        assert(a.active_devices() != b.active_devices());

        // Scheduler -> owned vCPU -> native snapshot -> dispatcher -> resident device.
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
            assert(info->owner_cpu == 7 && info->cpu_id < 2);
            assert(info->vmcs == 0x1000 + info->cpu_id * 0x1000);
            uint64_t val = 0;
            uint64_t committed = 0;
            const auto r = st.owner->active_devices()->handle_mmio(info->guest_gpa, 8, false, val, 100, &committed,
                                                                   stub_commit_mmio, info->owner_cpu);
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
        cpu_fixture cpus[2];
        syle::cpu_run_binding bindings[2];
        for (unsigned id = 0; id < 2; ++id) {
            auto &f = cpus[id];
            f.id = id;
            assert(lvs_init(&f.bank) && a.bind_cpu(id, &f.bank));
            f.native.enabled = true;
            assert(a.cpu(id)->bind_state({&f.native, &f.debug, &f.gp, &f.pf, &f.event}));
            f.ops = {&f, save, load, read, write, enter};
            bindings[id] = {&f.ops, nullptr, nullptr, 7};
        }
        assert(a.run_cpus(3, 2, nullptr, bindings, &fs).outcome == VM_ROUND_FAILED);
        assert(!cpus[0].entries && !cpus[1].entries);
        const auto run_res = a.run_cpus(3, 2, runnable, bindings, &fs);
        assert(run_res.outcome == VM_ROUND_YIELD && run_res.consumed == 3);
        assert(fs.pause_exits == 1 && fs.mmio_exits == 2 && fs.last_mmio_val != 0);
        // Another VM cannot execute these bindings without owning matching vCPUs.
        assert(b.bind_exit_handlers(handlers));
        assert(b.run_cpus(1, 2, runnable, bindings, &fs).outcome == VM_ROUND_FAILED);
        assert(cpus[0].entries + cpus[1].entries == 3);

        assert(cpus[0].entries + cpus[1].entries == 3);
        // Missing fresh exit terminates before any device handler can run.
        cpus[0].publish = cpus[1].publish = false;
        const auto failed = a.run_cpus(1, 2, runnable, bindings, &fs);
        assert(failed.outcome == VM_ROUND_FAILED && fs.mmio_exits == 2);
        for (unsigned id = 0; id < 2; ++id)
            assert(a.close_cpu(id, &cpus[id].bank));

        const auto previous_generation = a.active_handle().generation;
        // #1 Closed-loop teardown: destroy WITHOUT calling unbind_devices(); VM destructor must not trap!
        assert(a.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(ha), 0) == 0);
        assert(b.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(hb), 0) == 0);
        assert(a.active_devices() == nullptr && b.active_devices() == nullptr);
        const auto recreated = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(recreated > ha);
        auto *new_bank = a.create_devices();
        assert(new_bank && new_bank->hpet.count == 0 && !new_bank->legacy_ready && !new_bank->pit2_ready);
        assert(!new_bank->pci.pci.address && !new_bank->rtc.epoch && !new_bank->rtc_access.failed);
        assert(!new_bank->console.bar && !new_bank->post.last && !new_bank->ps2.key_pending);
        assert(!new_bank->ioapic.destination[3]);
        assert(!new_bank->firmware_config.stream.cursor && !new_bank->firmware_config.graphics.active);
        assert(a.active_handle().generation != previous_generation);
        // A callback may close admission, but cannot destroy the bank it is using.
        cpus[0] = {};
        auto &rebound = cpus[0];
        assert(lvs_init(&rebound.bank) && a.bind_cpu(0, &rebound.bank));
        rebound.native.enabled = true;
        assert(a.cpu(0)->bind_state({&rebound.native, &rebound.debug, &rebound.gp, &rebound.pf, &rebound.event}));
        rebound.ops = {&rebound, save, load, read, write, enter};
        bindings[0] = {&rebound.ops, nullptr, nullptr, 7};
        vm_exit_handlers closing{};

        struct close_context {
                syle::vmm *owner;
                lvs_state *bank;
        } close_context{&a, &rebound.bank};

        closing.ctx = &close_context;
        closing.on_pause = [](void *raw, const vm_exit_info *) {
            auto &context = *static_cast<struct close_context *>(raw);
            auto &owner = *context.owner;
            auto *cpu = owner.cpu(0);
            assert(!owner.close_cpu(0, context.bank) && owner.cpu(0) == cpu);
            assert(!owner.bind_cpu(0, context.bank));
            assert(!owner.unbind_devices());
            assert(owner.active_devices() && owner.cpu(0)->stopped());
            return VM_EXIT_CONTINUE;
        };
        assert(a.bind_exit_handlers(closing));
        assert(a.run_cpus(3, 1, runnable, bindings, nullptr).outcome == VM_ROUND_FAILED);
        assert(rebound.entries == 1);
        assert(a.close_cpu(0, &rebound.bank));
        assert(a.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(recreated), 0) == 0);
        assert(a.exit_manager() == 0 && b.exit_manager() == 0);
    }

    vm_cpu_result enter_cpu_via(syle_vm_handle h, uint32_t id, uint32_t owner_cpu, lvs_state *bank, const lvs_ops *ops,
                                lvs_result (*exec)(void *, lvs_state *, const lvs_ops *), void *c) noexcept {
        if (!h.owner)
            return {LVS_BAD_STATE, {}};
        const auto r = static_cast<syle::vm *>(h.owner)->enter_cpu(h.generation, id, owner_cpu, bank, ops, exec, c);
        return {r.status, r.exit};
    }

    void test_pinned_entry() {
        const guest_backend backend{stub_prepare, stub_start, stub_stop, stub_release, nullptr, nullptr, nullptr};
        const hv_instance_resources resources{stub_acq, stub_rel};
        syle::vmm owner;
        assert(owner.initialize(1, &backend, nullptr, &resources, nullptr));
        assert(owner.enable() == 0);
        const auto handle = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0 && owner.create_devices());
        cpu_fixture f;
        assert(lvs_init(&f.bank) && owner.bind_cpu(0, &f.bank));
        f.native.enabled = true;
        assert(owner.cpu(0)->bind_state({&f.native, &f.debug, &f.gp, &f.pf, &f.event}));
        f.ops = {&f, save, load, read, write, enter};
        const auto token = owner.active_handle();
        auto *machine = static_cast<syle::vm *>(token.owner);
        assert(enter_cpu_via(token, 0, 7, &f.bank, &f.ops, nullptr, nullptr).status == LVS_BAD_STATE);
        assert(!f.entries);

        struct context {
                syle_vm_handle token;
                cpu_fixture *cpu;
                syle::vmm *manager;
        } ctx{token, &f, &owner};

        auto round = [](void *raw, uint32_t) noexcept {
            auto &ctx = *static_cast<context *>(raw);
            auto stale = ctx.token;
            --stale.generation;
            assert(enter_cpu_via(stale, 0, 7, &ctx.cpu->bank, &ctx.cpu->ops, nullptr, nullptr).status ==
                   LVS_BAD_STATE);
            lvs_state foreign{};
            assert(enter_cpu_via(ctx.token, 0, 7, &foreign, &ctx.cpu->ops, nullptr, nullptr).status ==
                   LVS_BAD_STATE);
            assert(enter_cpu_via(ctx.token, 1, 7, &ctx.cpu->bank, &ctx.cpu->ops, nullptr, nullptr).status ==
                   LVS_BAD_STATE);
            const auto result = enter_cpu_via(ctx.token, 0, 7, &ctx.cpu->bank, &ctx.cpu->ops, nullptr, nullptr);
            assert(result.status == LVS_EXIT && result.exit.cpu_id == 0 && result.exit.owner_cpu == 7);
            assert(result.exit.reason == SYLE_EXIT_PAUSE && result.exit.vmcs == 0x1000 && result.exit.rip == 0x2000);
            assert(!ctx.manager->close_cpu(0, &ctx.cpu->bank));
            const auto custom = enter_cpu_via(
                ctx.token, 0, 7, &ctx.cpu->bank, &ctx.cpu->ops,
                [](void *raw, lvs_state *bank, const lvs_ops *ops) {
                    auto *fixture = static_cast<cpu_fixture *>(raw);
                    assert(bank == &fixture->bank && ops == &fixture->ops);
                    return syle_hvcpu_run_raw(bank, ops);
                },
                ctx.cpu);
            assert(custom.status == LVS_EXIT && custom.exit.reason == SYLE_EXIT_EPT_VIOLATION);
            assert(custom.exit.guest_gpa == syle::vm_devices::vdev::hpet_mmio_base);
            ctx.cpu->publish = false;
            const auto failed = enter_cpu_via(ctx.token, 0, 7, &ctx.cpu->bank, &ctx.cpu->ops, nullptr, nullptr);
            assert(failed.status == LVS_BAD_STATE && !failed.exit.valid);
            return syle::slice_outcome::yielded;
        };
        const auto result = machine->step(
            1, 1,
            [](void *, uint32_t) noexcept {
                return true;
            },
            round, &ctx);
        assert(result.outcome == VM_ROUND_YIELD && f.entries == 3);
        assert(owner.close_cpu(0, &f.bank));
        assert(owner.call(1, SYLE_GUEST_DESTROY, handle, 0) == 0);
        assert(enter_cpu_via(token, 0, 7, &f.bank, &f.ops, nullptr, nullptr).status == LVS_BAD_STATE);
        assert(owner.exit_manager() == 0);
    }

    void test_disk_retention() {
        const guest_backend backend{stub_prepare, stub_start, stub_stop, stub_release, nullptr, nullptr, nullptr};
        const hv_instance_resources resources{stub_acq, stub_rel};
        syle::vmm owner;
        assert(owner.initialize(1, &backend, nullptr, &resources, nullptr));
        assert(owner.enable() == 0);
        const auto handle = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0);
        auto *bank = owner.create_devices();
        assert(bank);
        bank->disk_attached = true;
        bank->disk_writable.bar = 0xc000;
        assert(!owner.unbind_devices());
        assert(owner.active_devices() && owner.active_devices()->state().disk_writable.bar == 0xc000);
        bank->disk_attached = false;
        bank->block_work.active = true;
        assert(!owner.unbind_devices());
        bank->block_work.active = false;
        bank->disk_access.busy = true;
        assert(!owner.unbind_devices());
        bank->disk_access.busy = false;
        assert(owner.unbind_devices());
        auto *next = owner.create_devices();
        assert(next && !next->disk_writable.bar && !next->disk_readonly.bar && !next->disk_attached);
        assert(owner.call(1, SYLE_GUEST_DESTROY, handle, 0) == 0);
        assert(owner.exit_manager() == 0);
    }

    void test_teardown_quarantine_retry() {
        struct counted_backend {
                unsigned starts{};
                unsigned stops{};
                unsigned releases{};
        } cb{};
        const guest_backend ops{
            [](void *, uint64_t) -> int { return 0; },
            [](void *raw) -> int {
                ++static_cast<counted_backend *>(raw)->starts;
                return 0;
            },
            [](void *raw) -> int {
                ++static_cast<counted_backend *>(raw)->stops;
                return 0;
            },
            [](void *raw) -> int {
                ++static_cast<counted_backend *>(raw)->releases;
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        syle::vmm owner(1);
        assert(owner.initialize(1, &ops, &cb, nullptr, nullptr));
        assert(owner.enable() == 0);
        const int64_t h = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0 && owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == 0);
        auto *dev_state = owner.create_devices();
        assert(dev_state != nullptr);
        dev_state->block_work.active = true;
        // backend.release() succeeds (resetting clock), then device retire() fails -> teardown_retry.
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(cb.stops == 1 && cb.releases == 1);
        // STOP and START must both be rejected while in teardown_retry (even with clock reset).
        assert(owner.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(cb.stops == 1 && cb.starts == 1 && cb.releases == 1);
        // Retry DESTROY resumes at device teardown with ZERO extra stop() or release() calls.
        dev_state->block_work.active = false;
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(cb.stops == 1 && cb.releases == 1);
        assert(owner.exit_manager() == 0);
    }

    void test_stop_retry_preserves_runtime_for_restart() {
        struct retry_backend {
                bool fail_stop{true};
                unsigned starts{};
                unsigned stops{};
                unsigned releases{};
        } rb{};
        const guest_backend ops{
            [](void *, uint64_t) -> int { return 0; },
            [](void *raw) -> int {
                ++static_cast<retry_backend *>(raw)->starts;
                return 0;
            },
            [](void *raw) -> int {
                auto &b = *static_cast<retry_backend *>(raw);
                ++b.stops;
                return b.fail_stop ? -1 : 0;
            },
            [](void *raw) -> int {
                ++static_cast<retry_backend *>(raw)->releases;
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        syle::vmm owner(1);
        assert(owner.initialize(1, &ops, &rb, nullptr, nullptr));
        assert(owner.enable() == 0);
        const int64_t h = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0);
        assert(owner.create_devices() != nullptr);
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == 0);

        // Transient STOP failure -> stop_retry; retry STOP -> STOPPED with runtime gate still open.
        assert(owner.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        rb.fail_stop = false;
        assert(owner.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0) == 0);
        assert(owner.call(1, SYLE_GUEST_STATUS, static_cast<uint64_t>(h), 0) == SYLE_GUEST_STOPPED);
        assert(owner.active_devices() != nullptr && owner.active_handle().generation != 0);

        // STOPPED must remain START-able with installed devices (runtime borrow gate stays open).
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == 0);
        assert(rb.starts == 2 && rb.stops == 2 && rb.releases == 0);
        const auto run_ops = vm_run_ops{
            &owner, nullptr,
            {[](void *, uint64_t, uint64_t *used) -> vm_round_outcome {
                *used = 1;
                return VM_ROUND_YIELD;
            }},
            0,
        };
        assert(owner.bind_execution(run_ops, 1));
        vm_run_result res{};
        assert(owner.run(&owner, res) && res.outcome == VM_ROUND_YIELD);

        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(rb.stops == 3 && rb.releases == 1);
        assert(owner.exit_manager() == 0);
    }

    void test_terminal_stop_for_drain_waits_for_runtime_drain() {
        struct drain_backend {
                unsigned stops{};
                unsigned releases{};
        } db{};
        const guest_backend ops{
            [](void *, uint64_t) -> int { return 0; },
            [](void *) -> int { return -1; },
            [](void *raw) -> int {
                ++static_cast<drain_backend *>(raw)->stops;
                return 0;
            },
            [](void *raw) -> int {
                ++static_cast<drain_backend *>(raw)->releases;
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        syle::vmm owner(1);
        assert(owner.initialize(1, &ops, &db, nullptr, nullptr));
        assert(owner.enable() == 0);
        const int64_t h = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0 && owner.create_devices() != nullptr);
        const auto rt = owner.active_handle();
        auto *vm_ptr = static_cast<syle::vm *>(rt.owner);
        assert(rt.generation != 0 && vm_ptr != nullptr);

        // START failure enters QUARANTINED(terminal).
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EBACKEND);
        assert(owner.call(1, SYLE_GUEST_STATUS, static_cast<uint64_t>(h), 0) == SYLE_GUEST_QUARANTINED);

        // Hold an active runtime reference so runtime gate close/drain cannot succeed yet.
        assert(vm_ptr->acquire_runtime(rt.generation));

        // DESTROY runs stop_for_drain (1 stop -> drain_retry) then quiesce_locked;
        // runtime drain fails, so release and device teardown must NOT run.
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(db.stops == 1 && db.releases == 0 && vm_ptr->devices() != nullptr);

        // Retry while runtime ref is still held: must not repeat backend.stop() or release.
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(db.stops == 1 && db.releases == 0 && vm_ptr->devices() != nullptr);

        // Release runtime reference; retry confirms drain and completes release + teardown once.
        vm_ptr->release_runtime();
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(db.stops == 1 && db.releases == 1 && vm_ptr->devices() == nullptr);
        assert(owner.exit_manager() == 0);
    }

    void test_failed_clock_stop_stays_quarantined() {
        struct clk_state {
                uint64_t ns{1000};
                bool fail_next{false};
        } cs{};
        struct be_counts {
                unsigned starts{};
                unsigned stops{};
                unsigned releases{};
        } bc{};
        const guest_backend ops{
            [](void *, uint64_t) -> int { return 0; },
            [](void *raw) -> int {
                ++static_cast<be_counts *>(raw)->starts;
                return 0;
            },
            [](void *raw) -> int {
                ++static_cast<be_counts *>(raw)->stops;
                return 0;
            },
            [](void *raw) -> int {
                ++static_cast<be_counts *>(raw)->releases;
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        syle::vmm owner(1);
        assert(owner.initialize(1, &ops, &bc, nullptr, nullptr));
        assert(owner.enable() == 0);
        const int64_t h = owner.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0);
        assert(owner.bind_clock(&cs, [](void *raw, uint64_t *out) -> bool {
            auto &c = *static_cast<clk_state *>(raw);
            if (c.fail_next)
                return false;
            *out = c.ns;
            c.ns += 100;
            return true;
        }));
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == 0);

        // Trigger clock failure while running so _clock.failed() is already latched before STOP.
        cs.fail_next = true;
        uint64_t now = 0;
        assert(!owner.clock_now_ns(now) && owner.clock().failed());

        // Normal STOP must quarantine (not expose STOPPED), and START must remain rejected.
        assert(owner.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(owner.call(1, SYLE_GUEST_STATUS, static_cast<uint64_t>(h), 0) == SYLE_GUEST_QUARANTINED);
        assert(owner.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(owner.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(bc.starts == 1 && bc.stops == 1 && bc.releases == 0);

        // DESTROY/teardown still succeeds cleanly once despite the failed clock.
        assert(owner.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(bc.stops == 1 && bc.releases == 1);
        assert(owner.exit_manager() == 0);
    }

}  // namespace

int main() {
    test_vmm_gate_and_closed_loop_ownership();
    test_disk_retention();
    test_pinned_entry();
    test_teardown_quarantine_retry();
    test_stop_retry_preserves_runtime_for_restart();
    test_terminal_stop_for_drain_waits_for_runtime_drain();
    test_failed_clock_stop_stays_quarantined();
    std::puts("P4 Arch: closed-loop ownership, VMM gate enforcement, and owned vCPU execution chain PASS");
    return 0;
}
