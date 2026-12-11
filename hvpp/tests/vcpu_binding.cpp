#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/cpu_native.h"
#include "../vmm.hpp"

static lvs_state banks[3];

struct machine {
        syle::vmm *root;
        lvs_state *bank;
        unsigned entries{}, releases{};
        bool stop_in_entry{}, recurse{}, fail_restore{}, recurse_capture{};
        lvs_ops ops{};
        lvn_context *native{};
        bool publish_exit{};
};

static int prepare(void *, uint64_t) {
    return 0;
}

static int empty(void *) {
    return 0;
}

static const guest_backend backend{prepare, empty, empty, empty, nullptr, nullptr, nullptr};

static int acquire(void *) {
    return 0;
}

static int release(void *x) {
    ++static_cast<machine *>(x)->releases;
    return 0;
}

static const hv_instance_resources resources{acquire, release};

static bool save(void *x, uint8_t *p) {
    auto &m = *static_cast<machine *>(x);
    if (m.recurse_capture) {
        m.recurse_capture = false;
        auto *cpu = m.root->cpu(0);
        assert(!m.bank->host_dirty);  // Reentry before the hardware marks host dirty.
        assert(lvs_run(m.bank, &m.ops) == LVS_BAD_STATE);
        cpu->request_stop();
        assert(!cpu->stopped() && !cpu->state() && !cpu->resume());
        assert(!m.root->close_cpu(0, m.bank));
    }
    std::memset(p, 0, sizeof(lvs_image::fx));
    return true;
}

static bool load(void *x, const uint8_t *p) {
    auto &m = *static_cast<machine *>(x);
    return !(m.fail_restore && p == m.bank->host.fx);
}

static bool read(void *, uint32_t, uint64_t *p) {
    *p = 17;
    return true;
}

static bool write(void *, uint32_t, uint64_t) {
    return true;
}

static bool enter(void *x) {
    auto &m = *static_cast<machine *>(x);
    ++m.entries;
    if (m.publish_exit)
        m.native->exit = {
            0x1000,     0x1234,    0x202, 0, 0, 0, 10, 2, CPU_EXIT_BASIC | CPU_EXIT_LENGTH | CPU_EXIT_EVENTS,
            0x80000020, 0x80000021};
    auto *cpu = m.root->cpu(0);
    if (m.stop_in_entry)
        cpu->request_stop();
    if (m.recurse) {
        assert(lvs_run(m.bank, &m.ops) == LVS_BAD_STATE);
        assert(!m.root->close_cpu(0, m.bank));
    }
    return true;
}

static lvs_result external(void *x, lvs_state *bank, const lvs_ops *ops) {
    assert(bank == static_cast<machine *>(x)->bank);
    return syle_hvcpu_run_raw(bank, ops);
}

static void init(machine &m, syle::vmm &root, lvs_state &bank) {
    m.root = &root;
    m.bank = &bank;
    m.ops = {&m, save, load, read, write, enter};
    assert(root.initialize(1, &backend, &m, &resources, &m));
    assert(!root.bind_cpu(0, &bank));
    assert(root.enable() == 0 && lvs_init(&bank));
    assert(root.bind_cpu(0, &bank) && root.bind_cpu(0, &bank));
}

int main() {
    syle::vmm a, b;
    machine first{}, second{};
    init(first, a, banks[0]);
    init(second, b, banks[1]);
    assert(a.cpu(0) != b.cpu(0));
    assert(!a.bind_cpu(1, &banks[0]) && !a.bind_cpu(SYLE_GUEST_MAX_VCPUS, &banks[2]));
    auto *cpu = a.cpu(0);
    auto handle = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0 && a.call(1, SYLE_GUEST_START, handle, 0) == 0);
    assert(a.call(1, SYLE_GUEST_STOP, handle, 0) == 0 && cpu->stopped());
    assert(lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE && !first.entries);
    assert(a.call(1, SYLE_GUEST_START, handle, 0) == 0 && !cpu->stopped());
    cpu->request_stop();
    assert(a.call(1, SYLE_GUEST_STEP, handle, 0) == -SYLE_GUEST_ESTATE && cpu->stopped());
    assert(a.call(1, SYLE_GUEST_STOP, handle, 0) == 0);
    assert(a.call(1, SYLE_GUEST_START, handle, 0) == 0 && !cpu->stopped());
    assert(cpu->run(&first.ops) == LVS_EXIT && first.entries == 1);
    assert(lvs_run(&banks[0], &first.ops) == LVS_EXIT && first.entries == 2);
    first.stop_in_entry = true;
    assert(syle_vcpu_run_with(&banks[0], &first.ops, &first, external) == LVS_EXIT);
    assert(cpu->stopped() && lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE);
    assert(lvs_run(&banks[1], &second.ops) == LVS_EXIT);
    first.stop_in_entry = false;
    assert(cpu->resume());
    first.fail_restore = true;
    assert(lvs_run(&banks[0], &first.ops) == LVS_HOST_DIRTY && banks[0].host_dirty);
    assert(!a.close_cpu(0, &banks[0]));
    assert(a.shutdown() == -SYLE_GUEST_EQUARANTINED && !first.releases);
    assert(a.cpu(0) == cpu && a.irq().has_cpu(0) && a.irq().cpu_count() == 1);
    first.fail_restore = false;
    assert(lvs_restore_host(&banks[0], &first.ops));
    assert(!cpu->resume());  // Recovery permits cleanup, not replay.
    assert(a.close_cpu(0, &banks[0]) && !banks[0].execution);
    assert(!a.irq().has_cpu(0) && a.irq().cpu_count() == 0);
    assert(a.shutdown() == 0 && first.releases == 1);
    second.recurse = true;
    assert(lvs_run(&banks[1], &second.ops) == LVS_BAD_STATE && second.entries == 2);
    assert(!b.cpu(0)->resume());
    assert(!b.close_cpu(0, &banks[0]));
    assert(b.close_cpu(0, &banks[1]) && b.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    assert(lvs_run(&banks[0], &first.ops) == LVS_EXIT);
    assert(a.close_cpu(0, &banks[0]) && a.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    first.recurse_capture = true;
    assert(lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE);
    assert(a.cpu(0)->stopped() && !a.cpu(0)->resume());
    assert(a.close_cpu(0, &banks[0]) && a.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    lvn_context native{};
    native.enabled = true;
    fbd_bank debug{};
    vcpu_gp_event gp{};
    vcpu_debug_pf pf{};
    struct vcpu_event_commit event{};
    cpu = a.cpu(0);
    assert(cpu->bind_state({&native, &debug, &gp, &pf, &event}));
    first.native = &native;
    first.publish_exit = true;
    const auto exited = cpu->run_exit(7, &first.ops);
    assert(exited.status == LVS_EXIT && exited.exit.vmcs == 0x1000);
    assert(exited.exit.owner_cpu == 7 && exited.exit.cpu_id == 0 && exited.exit.reason == 10 &&
           exited.exit.rip == 0x1234);
    assert(exited.exit.valid == (CPU_EXIT_BASIC | CPU_EXIT_LENGTH | CPU_EXIT_EVENTS));
    assert(exited.exit.vectoring == 0x80000020 && exited.exit.interruption == 0x80000021);
    first.publish_exit = false;
    const auto stale = cpu->run_exit(7, &first.ops);
    assert(stale.status == LVS_BAD_STATE && !stale.exit.valid && !stale.exit.vmcs);
    assert(cpu->stopped() && !cpu->resume());
    // Sparse bind/close/rebind keeps vm::irq() exact membership synchronized.
    banks[2] = {};
    assert(lvs_init(&banks[2]));
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && !a.irq().has_cpu(2) && a.irq().cpu_count() == 1);
    assert(a.cpu(0)->lapic() == a.irq().lapic(0) && a.cpu(0)->lapic() != nullptr);
    assert(a.bind_cpu(2, &banks[2]));
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2 &&
           a.irq().lapic(1) == nullptr && a.irq().lapic(2) != nullptr &&
           a.cpu(2)->lapic() == a.irq().lapic(2));
    assert(a.close_cpu(2, &banks[2]) && !a.irq().has_cpu(2) && a.irq().cpu_count() == 1 &&
           a.irq().lapic(2) == nullptr && a.cpu(2) == nullptr);
    assert(a.bind_cpu(2, &banks[2]) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2 &&
           a.cpu(2)->lapic() == a.irq().lapic(2));
    // Guest destroy (vm::dispose) clears guest IRQ state without dropping bound vCPU membership.
    handle = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0 && a.call(1, SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2);
    assert(a.bind_cpu(0, &banks[0]) && a.irq().has_cpu(0) && a.irq().cpu_count() == 2);
    assert(a.close_cpu(2, &banks[2]) && !a.irq().has_cpu(2));
    assert(a.close_cpu(0, &banks[0]) && !a.irq().has_cpu(0) && a.irq().cpu_count() == 0 && a.shutdown() == 0);
    // Reusing the same retained vCPU slot across Guests resets exc_unit/idle_pol on successful dispose.
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    struct mock_hw {
            unsigned writes{};
    } hw{};
    auto mock_write = [](void *ctx, uint32_t, uint64_t) noexcept -> bool {
        ++static_cast<mock_hw *>(ctx)->writes;
        return true;
    };
    const auto g1 = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(g1 > 0 && a.call(1, SYLE_GUEST_START, g1, 0) == 0);
    auto *retained = a.cpu(0);
    assert(retained->exc().stage_nmi(mock_write, &hw) && retained->exc().pending());
    assert(retained->idle().enter_halt(0x1000, 0x202, 0, mock_write, &hw) == syle::idle_rc::committed &&
           retained->idle().halted());
    const unsigned writes_g1 = hw.writes;
    assert(writes_g1 > 0);
    assert(a.call(1, SYLE_GUEST_DESTROY, g1, 0) == 0);
    assert(a.cpu(0) == retained && a.irq().has_cpu(0));
    assert(!retained->exc().pending() && !retained->idle().halted());
    const auto g2 = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(g2 > g1 && a.call(1, SYLE_GUEST_START, g2, 0) == 0);
    assert(a.cpu(0) == retained);
    assert(retained->exc().stage_nmi(mock_write, &hw) && retained->exc().pending());
    assert(retained->idle().enter_halt(0x2000, 0x202, 0, mock_write, &hw) == syle::idle_rc::committed &&
           retained->idle().halted());
    assert(hw.writes > writes_g1);
    assert(a.call(1, SYLE_GUEST_DESTROY, g2, 0) == 0);
    assert(!retained->exc().pending() && !retained->idle().halted());
    assert(a.close_cpu(0, &banks[0]) && !a.irq().has_cpu(0) && a.irq().cpu_count() == 0 && a.shutdown() == 0);
    std::puts(
        "vcpu/hvcpu: VM ownership, direct/ABI/external execution, stop/resume, failure retention, reentry and "
        "recreation PASS");
    return 0;
}
