#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/cpu_native.h"
#include "../vm/vcpu/state.h"
#include "../vm/vcpu/vcpu.hpp"

namespace {
    struct vmcs {
            uint64_t rsp{99}, entry{0x5500};
            unsigned reads{}, writes{}, fail_write{};
            bool fail_read{};
            uint32_t fields[8]{};
            uint64_t values[8]{};
    };

    bool read(void *c, uint32_t field, uint64_t *value) {
        auto &v = *static_cast<vmcs *>(c);
        ++v.reads;
        *value = field == 0x681c ? v.rsp : v.entry;
        return !v.fail_read;
    }

    bool write(void *c, uint32_t field, uint64_t value) {
        auto &v = *static_cast<vmcs *>(c);
        v.fields[v.writes] = field;
        v.values[v.writes++] = value;
        return v.writes != v.fail_write;
    }

    void registers() {
        uint64_t raw[15];
        for (unsigned i = 0; i < 15; ++i)
            raw[i] = 100 + i;
        vmcs v;
        syle::cpu_registers regs(raw, {&v, read, write});
        const unsigned order[16] = {0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
        for (unsigned i = 0; i < 16; ++i) {
            uint64_t value;
            assert(regs.read(i, value) && value == (i == 4 ? 99 : raw[order[i]]));
        }
        assert(v.reads == 1);
        uint64_t value = 17;
        v.fail_read = true;
        assert(!regs.read(4, value) && value == 17);
        assert(!regs.read(16, value) && value == 17);
        assert(regs.write(15, 987) && raw[14] == 987 && !v.writes);
        assert(regs.write(4, 123) && v.fields[0] == 0x681c && v.values[0] == 123);
        assert(!regs.write(16, 123));
        assert(!cpu_gpr_read(raw, 0, nullptr, nullptr, nullptr));
        assert(!cpu_gpr_write(nullptr, 0, 0, nullptr, nullptr));
    }

    void controls() {
        const cpu_control_state old{1, 2, 3, 4, false}, next{0x80000001, 0x4000, 0x20, 0x500, true};
        const cpu_fixed_bits caps{0x80000021, UINT64_MAX, 0x2000, UINT64_MAX};
        for (unsigned fail = 1; fail <= 7; ++fail) {
            auto current = old;
            vmcs v;
            v.fail_write = fail;
            const cpu_vmcs_io io{&v, read, write};
            assert(cpu_control_commit(&current, &next, &caps, &io) == CPU_CONTROL_PARTIAL);
            assert(current.cr0 == old.cr0 && current.cr3 == old.cr3 && current.cr4 == old.cr4 &&
                   current.efer == old.efer && current.ia32e == old.ia32e && v.writes == fail);
        }
        auto current = old;
        vmcs v;
        const cpu_vmcs_io io{&v, read, write};
        assert(cpu_control_commit(&current, &next, &caps, &io) == CPU_CONTROL_COMMITTED);
        assert(current.cr0 == next.cr0 && current.efer == next.efer && current.ia32e);
        assert(v.values[0] == 0x80000021 && v.values[1] == next.cr0 && v.values[3] == 0x2020);
        assert(v.fields[6] == 0x4012 && v.values[6] == 0x5700);
        v.fail_read = true;
        v.writes = 0;
        assert(cpu_control_commit(&current, &old, &caps, &io) == CPU_CONTROL_REJECTED && !v.writes);
        assert(current.cr0 == next.cr0 && current.efer == next.efer);
        v.fail_read = false;
        auto bad = caps;
        bad.cr4_fixed1 = 0;
        v.writes = 0;
        assert(!cpu_control_commit(&current, &old, &bad, &io) && !v.writes);
    }

    struct machine {
            lvs_state bank{};
            hv_msr_lists lists{};
            uint64_t physical[LVS_MSR_COUNT]{};
            unsigned entries{}, reads{}, saves{}, loads{};
            bool entry_fail{}, guest_save_fail{}, host_load_fail{}, restore_fail{};
    };

    unsigned msr_index(uint32_t n) {
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (lvs_msr_ids[i] == n)
                return i;
        assert(false);
        return 0;
    }

    bool save(void *c, uint8_t *out) {
        auto &m = *static_cast<machine *>(c);
        ++m.saves;
        if (out == m.bank.guest.fx && m.guest_save_fail)
            return false;
        std::memset(out, 0, sizeof m.bank.guest.fx);
        return true;
    }

    bool load(void *c, const uint8_t *in) {
        auto &m = *static_cast<machine *>(c);
        ++m.loads;
        return !(in == m.bank.host.fx && m.host_load_fail);
    }

    bool get(void *c, uint32_t n, uint64_t *out) {
        auto &m = *static_cast<machine *>(c);
        ++m.reads;
        *out = m.physical[msr_index(n)];
        return true;
    }

    bool put(void *c, uint32_t n, uint64_t value) {
        auto &m = *static_cast<machine *>(c);
        if (m.restore_fail)
            return false;
        m.physical[msr_index(n)] = value;
        return true;
    }

    bool enter(void *c) {
        auto &m = *static_cast<machine *>(c);
        ++m.entries;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
            m.physical[i] = m.entry_fail ? 999 : m.lists.host[i].value;
            m.lists.guest[i].value += 7;
        }
        return !m.entry_fail;
    }

    void init(machine &m) {
        assert(lvs_init(&m.bank));
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
            m.physical[i] = 1000 + i;
            m.bank.guest.msr[i] = 10 + i;
            m.lists.host[i].msr = m.lists.guest[i].msr = lvs_msr_ids[i];
        }
    }

    void lists() {
        for (unsigned failure = 0; failure < 4; ++failure) {
            machine m;
            init(m);
            const lvs_ops ops{&m, save, load, get, put, enter};
            uint64_t slice = 0;
            m.entry_fail = failure == 1;
            m.guest_save_fail = failure == 2;
            m.host_load_fail = failure == 3;
            auto result = syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 1);
            assert(m.entries == 1 && m.reads == LVS_MSR_COUNT && slice == 1);
            if (!failure) {
                assert(result == LVS_EXIT && m.bank.guest_valid && !m.bank.host_dirty);
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    assert(m.bank.guest.msr[i] == 17 + i && m.physical[i] == 1000 + i);
                assert(syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 1) == LVS_EXIT && m.reads == LVS_MSR_COUNT);
                assert(syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 2) == LVS_EXIT &&
                       m.reads == 2 * LVS_MSR_COUNT);
            } else if (failure == 1) {
                assert(result == LVS_ENTRY_FAILED && !m.bank.host_dirty && m.bank.guest.msr[0] == 10);
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    assert(m.physical[i] == 1000 + i);
            } else if (failure == 2)
                assert(result == LVS_GUEST_CAPTURE_FAILED && !m.bank.guest_valid && !m.bank.host_dirty);
            else {
                assert(result == LVS_HOST_DIRTY && m.bank.host_dirty);
                auto foreign = ops;
                foreign.ctx = nullptr;
                assert(!lvs_restore_host(&m.bank, &foreign));
                m.host_load_fail = false;
                assert(lvs_restore_host(&m.bank, &ops) && !m.bank.host_dirty);
            }
        }
        machine m;
        init(m);
        const lvs_ops ops{&m, save, load, get, put, enter};
        uint64_t slice = 0;
        assert(syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 0) == LVS_BAD_STATE && !m.entries);
        m.lists.guest[0].reserved = 1;
        assert(syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 1) == LVS_BAD_STATE && !m.saves);
        m.lists.guest[0].reserved = 0;
        m.entry_fail = m.restore_fail = true;
        assert(syle_hvcpu_run_list(&m.bank, &ops, &m.lists, &slice, 1) == LVS_HOST_DIRTY && m.bank.host_dirty);
        m.restore_fail = false;
        assert(lvs_restore_host(&m.bank, &ops));
    }

    void admission() {
        machine m;
        init(m);
        const lvs_ops ops{&m, save, load, get, put, enter};
        syle::vcpu cpu(0, m.bank);
        lvn_context native{};
        fbd_bank debug{};
        vcpu_gp_event gp{};
        vcpu_debug_pf pf{};
        struct vcpu_event_commit event{};
        cpu_state_binding state{&native, &debug, &gp, &pf, &event};
        assert(syle_vcpu_bind_state(&m.bank, &state) && syle_vcpu_bind_state(&m.bank, &state));
        assert(cpu.run(&ops) == LVS_BAD_STATE && !m.entries);
        native.enabled = true;
        gp.pending = true;
        event.vector = 48;
        assert(cpu.run(&ops) == LVS_BAD_STATE && !m.entries);
        event.vector = 0;
        assert(cpu_local_events_valid(&gp, &pf, &event));
        pf.pending = true;
        assert(!cpu_local_events_valid(&gp, &pf, &event));
        pf.pending = false;
        debug.failed = true;
        assert(cpu.run(&ops) == LVS_BAD_STATE && !m.entries);
        debug.failed = false;
        gp.pending = false;
        event.vector = 3;
        assert(cpu.run(&ops) == LVS_BAD_STATE);
        event.vector = 0;
        auto other = state;
        lvn_context foreign{};
        other.native = &foreign;
        assert(!cpu.bind_state(other));
        assert(cpu.run(&ops) == LVS_EXIT && m.entries == 1);
        assert(cpu.close());
    }
}  // namespace

int main() {
    registers();
    controls();
    lists();
    admission();
    std::puts(
        "C++ CPU state: register/VMCS coherence, MSR-list restore failures, bank identity and unified entry gates "
        "PASS");
    return 0;
}
