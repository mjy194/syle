#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/cpu_abi.h"
#include "../vmm.hpp"

static lvs_state banks[3];

struct machine {
        syle::vmm *root;
        lvs_state *bank;
        unsigned entries{}, releases{};
        bool stop_in_entry{}, recurse{}, fail_restore{}, recurse_capture{};
        lvs_ops ops{};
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
        auto *cpu = m.root->machine().cpu(0);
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
    auto *cpu = m.root->machine().cpu(0);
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
    assert(a.machine().cpu(0) != b.machine().cpu(0));
    assert(!a.bind_cpu(1, &banks[0]) && !a.bind_cpu(SYLE_GUEST_MAX_VCPUS, &banks[2]));
    auto *cpu = a.machine().cpu(0);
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
    assert(a.machine().cpu(0) == cpu);
    first.fail_restore = false;
    assert(lvs_restore_host(&banks[0], &first.ops));
    assert(!cpu->resume());  // Recovery permits cleanup, not replay.
    assert(a.close_cpu(0, &banks[0]) && !banks[0].execution);
    assert(a.shutdown() == 0 && first.releases == 1);
    second.recurse = true;
    assert(lvs_run(&banks[1], &second.ops) == LVS_BAD_STATE && second.entries == 2);
    assert(!b.machine().cpu(0)->resume());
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
    assert(a.machine().cpu(0)->stopped() && !a.machine().cpu(0)->resume());
    assert(a.close_cpu(0, &banks[0]) && a.shutdown() == 0);
    std::puts(
        "vcpu/hvcpu: VM ownership, direct/ABI/external execution, stop/resume, failure retention, reentry and "
        "recreation PASS");
    return 0;
}
