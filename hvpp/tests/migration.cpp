#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/vm.hpp"

namespace {
    using namespace syle;
    constexpr auto ok = hv_status::ok;
    constexpr uint64_t base = 0x200000;
    constexpr uint64_t single = (1ull << 25) | (1ull << 41);
    constexpr uint64_t global = (1ull << 26) | (1ull << 42);
    constexpr uint64_t invalidations = (1ull << 20) | (1ull << 32);
    struct backend : vmx::backend {
        static hv_status probe(hv_caps &caps) noexcept {
            caps.has_ept_npt = true;
            caps.phys_addr_bits = 48;
            return ok;
        }
    };

    enum class failure { none, busy, timeout, read, clear, ept, vpid, load, host, release };
    failure fault{};
    unsigned here{}, fault_core{};
    bool fail(failure op) { return here == fault_core && fault == op; }
    struct core {
        vmx_session sess{};
        uint64_t current{};
        unsigned clears{}, loads{}, epts{}, vpids{}, entries{};
    } cores[2];
    core &local(void *ctx) {
        assert(ctx == &cores[here]);
        return cores[here];
    }
    // VMCS fields live with the page, even when a different VMCS is current.
    constexpr unsigned capacity = 6; // two VMCS + two vAPIC + two MSR bitmap pages
    alignas(4096) unsigned char pages[capacity][4096];
    bool used[capacity]{};
    uint64_t fields[capacity][0x7000]{};
    unsigned index_for(uint64_t pa) {
        assert(pa >= base && pa < base + sizeof(pages) && !(pa & 4095));
        return (pa - base) >> 12;
    }
    uint64_t &field(core &c, unsigned encoding) {
        assert(encoding < 0x7000);
        return fields[index_for(c.current)][encoding];
    }
    struct delayed {
        bool (*fn)(void *) noexcept;
        void *arg;
        uint64_t token;
        bool retired;
    } late{};
    bool all{}, pio{};
    void register_core(unsigned id) {
        auto &c = cores[id];
        auto &s = c.sess;
        s.cpu.active = true;
        s.basic = 0x42;
        s.caps.physical_bits = 48;
        s.caps.ept = invalidations | single;
        s.host.cs = 8;
        s.host.cr3 = (id + 1u) * 4096u;
        s.ops.context = &c;
        s.ops.read_msr = [](void *ctx, uint32_t msr, uint64_t *value) {
            local(ctx);
            *value = (msr == 0x487 || msr == 0x489) ? UINT64_MAX : 0;
            return true;
        };
        s.ops.vmclear = [](void *ctx, uint64_t pa) {
            auto &c = local(ctx);
            ++c.clears;
            if (fail(failure::clear)) return false;
            if (c.current == pa) c.current = 0;
            return true;
        };
        s.ops.vmptrld = [](void *ctx, uint64_t pa) {
            auto &c = local(ctx);
            assert(cores[1 - here].current != pa);
            ++c.loads;
            c.current = pa; // ambiguous failure after selection
            return !fail(failure::load);
        };
        s.ops.vmwrite = [](void *ctx, uint32_t encoding, uint64_t value) {
            field(local(ctx), encoding) = value;
            return !(fail(failure::host) && encoding == 0x6c02);
        };
        s.ops.invept = [](void *ctx, uint64_t token) {
            ++local(ctx).epts;
            assert(all ? !token : token != 0);
            return !fail(failure::ept);
        };
        backend::pcpu_transport tr{};
        tr.session = &s;
        tr.run_ctx = &c;
        tr.current_vmcs = [](void *ctx) noexcept { return local(ctx).current; };
        tr.switch_vmcs = [](void *ctx, uint64_t, uint64_t pa) noexcept {
            return local(ctx).sess.ops.vmptrld(ctx, pa);
        };
        tr.vmread = [](void *ctx, uint32_t encoding, uint64_t *out) noexcept {
            *out = field(local(ctx), encoding);
            return !fail(failure::read);
        };
        tr.invvpid = [](void *ctx, uint16_t id, bool wide) noexcept {
            ++local(ctx).vpids;
            assert(id == 7 && wide == all);
            return !fail(failure::vpid);
        };
        tr.enter_native = [](void *raw) noexcept {
            auto &frame = *static_cast<vmx::native_entry_ctx *>(raw);
            auto &c = cores[here];
            ++c.entries;
            assert(field(c, 0x6c02) == c.sess.host.cr3);
            frame.resume = 1;
            field(c, 0x4402) = pio ? 30 : 12; // scalar OUT or HLT
            field(c, 0x440c) = 1;
            return true;
        };
        tr.xstate_save = [](void *, hv_xstate *) noexcept { return true; };
        tr.xstate_load = [](void *, const hv_xstate *, bool) noexcept { return true; };
        tr.read_msr = [](void *, uint32_t, uint64_t *value) noexcept { *value = 0; return true; };
        tr.write_msr = [](void *, uint32_t, uint64_t) noexcept { return true; };
        assert(backend::register_pcpu(id, tr) == ok);
    }

    host_ops platform() {
        host_ops ops{};
        ops.pages.alloc_page = [](void *, uint64_t &pa, void *&va) noexcept {
            for (unsigned i = 0; i < capacity; ++i) {
                if (used[i]) continue;
                used[i] = true;
                pa = base + i * 4096;
                va = pages[i];
                std::memset(fields[i], 0, sizeof(fields[i]));
                return true;
            }
            return false;
        };
        ops.pages.try_free_page = [](void *, uint64_t pa, void *va) noexcept {
            const auto i = index_for(pa);
            assert(used[i] && va == pages[i] && cores[0].current != pa && cores[1].current != pa);
            if (fault == failure::release) return false;
            used[i] = false;
            return true;
        };
        ops.smp.current_pcpu = [](void *) noexcept { return here; };
        ops.smp.call_on_pcpu = [](void *, uint32_t target, bool (*fn)(void *) noexcept, void *arg,
                                  uint64_t token) noexcept {
            assert(here == 0 && target == 1 && token);
            if (fault == failure::busy) return smp_call_status::busy;
            if (fault == failure::timeout) {
                late = {fn, arg, token, false};
                return smp_call_status::timed_out_unconfirmed;
            }
            here = 1;
            const bool done = fn(arg);
            here = 0;
            return done ? smp_call_status::ok : smp_call_status::failed;
        };
        ops.smp.is_call_retired = [](void *, uint32_t target, uint64_t token) noexcept {
            assert(target == 1 && token == late.token);
            return late.retired;
        };
        return ops;
    }

    hv host;
    domain root;
    vm guest;
    vmx::native_entry_ctx frames[2];
    void start() {
        register_core(0);
        register_core(1);
        assert(host.init_backend<backend>(platform()) == ok);
        hv_cpu_controls controls{};
        controls.intercept_msr = true;
        assert(host.create_domain(root, controls) == ok);
        alignas(4096) static uint64_t table[4][512];
        static unsigned next{};
        const stage2_table_ops tables{table,
            [](void *, unsigned, uint64_t) noexcept {
                assert(next < 4);
                return reinterpret_cast<uint64_t>(table[next++]);
            },
            [](void *, uint64_t pa) noexcept -> uint64_t * {
                for (auto &t : table) if (reinterpret_cast<uint64_t>(t) == pa) return t;
                return nullptr;
            },
            [](void *, uint64_t pa) noexcept {
                for (auto &t : table) if (reinterpret_cast<uint64_t>(t) == pa) return true;
                return false;
            }};
        const stage2_control_ops ctrl{table, [](void *) noexcept { return true; },
            [](void *, uint64_t) noexcept { return true; }, [](void *) noexcept { return true; },
            [](void *) noexcept { return true; }};
        const domain::mapping_policy policy{table, 1, [](void *, uint64_t n) noexcept { return n; },
            [](void *, uint64_t, uint64_t, uint64_t, uint64_t, uint8_t, uint8_t) noexcept { return true; },
            [](void *, uint64_t) noexcept {}};
        assert(root.init_slat(48, tables, ctrl, policy) == ok);
        assert(guest.bind_memory(root, &guest));
        assert(guest.memory()->map_ram(0x1000, {0x400000, 4096, nullptr}, 3, 6, false));
        assert(guest.memory()->pub());
    }
    vp &create(unsigned id, unsigned owner) {
        assert(root.create_vp(id) == ok);
        auto *p = root.get_vp(id);
        assert(p && guest.create_cpu(id, *p));
        assert(guest.migrate_cpu(id, 1) == hv_status::not_bound);
        frames[id] = {};
        p->on_native_bound(&frames[id], frames[id].gpr, &frames[id].resume);
        assert(p->bind_pcpu(owner) == ok && p->pin_pcpu(true) == ok);
        field(cores[owner], 0x401e) |= 1u << 5;
        field(cores[owner], 0) = 7;
        return *p;
    }
    void remove(unsigned id) {
        assert(guest.destroy_cpu(id));
        assert(root.destroy_vp(id) == ok);
    }
    void roundtrip() {
        auto &p = create(0, 0);
        auto &q = create(1, 1);
        for (bool live : used) assert(live);
        const auto pa = p.vmcs_pa();
        auto &src = cores[0];
        auto &dst = cores[1];
        const auto clears = src.clears;
        {
            vm::parallel_round round(guest, 3);
            assert(round.status() == ok && guest.migrate_cpu(0, 1) == hv_status::busy);
        }
        assert(p.bind_pcpu(1) == hv_status::busy && p.unbind_pcpu() == hv_status::busy);
        ++dst.sess.basic;
        assert(guest.migrate_cpu(0, 1) == hv_status::unsupported);
        --dst.sess.basic;
        assert(src.clears == clears && !p.quarantined());
        hv_exit out{};
        assert(p.run(out) == ok && frames[0].resume);
        frames[0].gpr[3] = 123;
        frames[0].cr2 = 0xabc;
        // These fields include state deliberately absent from hv_sregs.
        for (auto f : {0x4824u, 0x4826u, 0x6822u, 0x681eu, 0x6802u, 0x280au, 0x6004u, 0x4016u, 0x2010u})
            field(src, f) = f + 1;
        const auto before = dst.entries;
        assert(guest.migrate_cpu(0, 1) == ok);
        assert(src.clears == clears + 1 && src.current == 0 && dst.current == pa);
        assert(p.bound_pcpu() == 1 && p.pcpu_pinned() && !frames[0].resume && dst.entries == before);
        assert(frames[0].gpr[3] == 123 && frames[0].cr2 == 0xabc);
        for (auto f : {0x4824u, 0x4826u, 0x6822u, 0x681eu, 0x6802u, 0x280au, 0x6004u, 0x4016u, 0x2010u})
            assert(field(dst, f) == f + 1);
        assert(src.epts == 1 && src.vpids == 1 && dst.epts == 1 && dst.vpids == 1);
        assert(p.run(out) == hv_status::invalid_state && dst.entries == before);
        here = 1;
        assert(p.run(out) == ok && dst.entries == before + 1);
        assert(q.run(out) == ok && dst.current == q.vmcs_pa());
        here = 0;
        fault = failure::busy;
        assert(guest.migrate_cpu(0, 0) == hv_status::busy && !p.quarantined());
        fault = failure::none;
        all = true;
        for (auto &c : cores) c.sess.caps.ept = invalidations | global;
        assert(guest.migrate_cpu(0, 0) == ok && p.vmcs_pa() == pa && !frames[0].resume);
        assert(p.run(out) == ok && src.epts == 2 && src.vpids == 2);
        all = false;
        for (auto &c : cores) c.sess.caps.ept = invalidations | single;
        field(src, 0x401e) &= ~(1u << 5);
        assert(guest.migrate_cpu(0, 1) == ok && src.vpids == 2 && dst.vpids == 2);
        assert(guest.destroy_cpu(0));
        fault = failure::release;
        assert(root.destroy_vp(0) == hv_status::hw_fault && root.active_vps() == 2);
        fault = failure::none;
        remove(1);
        assert(root.destroy_vp(0) == ok);
        create(0, 1);
        create(1, 0);
        for (bool live : used) assert(live);
        remove(0);
        remove(1);
    }
    void rejected() {
        auto &p = create(0, 0);
        hv_exit out{};
        pio = true;
        assert(p.run(out) == ok && p.io_pending());
        assert(guest.migrate_cpu(0, 1) == hv_status::busy && p.migrate_pcpu(1) == hv_status::busy);
        assert(p.complete_io(out.io.id, {hv_io_outcome::rejected}) == ok);
        pio = false;
        here = 1;
        assert(guest.migrate_cpu(0, 1) == hv_status::invalid_state);
        here = 0;
        hv_cpu_controls controls{};
        controls.enable_nested = true;
        assert(p.set_controls(controls) == ok && guest.migrate_cpu(0, 1) == hv_status::busy);
        controls.enable_nested = false;
        assert(p.set_controls(controls) == ok);
        assert(p.enter_nested_l2(0x1000, 0x9000) == ok);
        assert(guest.migrate_cpu(0, 1) == hv_status::busy && p.migrate_pcpu(1) == hv_status::busy);
        assert(p.bound_pcpu() == 0 && p.pcpu_pinned() && !p.quarantined());
        assert(p.drain_nested_l2() == ok);
        remove(0);
    }
    void failure_case(failure f, unsigned source, unsigned broken) {
        auto &p = create(0, source);
        fault = f;
        fault_core = broken;
        const auto pa = p.vmcs_pa();
        assert(guest.migrate_cpu(0, 1 - source) == hv_status::hw_fault);
        hv_exit out{};
        assert(p.quarantined() && p.run(out) == hv_status::invalid_state);
        assert(p.migrate_pcpu(source) == hv_status::invalid_state);
        assert(guest.destroy_cpu(0));
        const auto clears = cores[broken].clears;
        if (f == failure::timeout) {
            assert(root.destroy_vp(0) == hv_status::hw_fault && used[index_for(pa)]);
            fault = failure::none;
            here = 1;
            assert(late.fn(late.arg));
            here = 0;
            late.retired = true;
        } else if (f == failure::ept || f == failure::vpid || f == failure::clear || f == failure::busy) {
            assert(root.destroy_vp(0) == hv_status::hw_fault && used[index_for(pa)]);
        } else if (f == failure::host || f == failure::load) {
            fault = failure::clear;
            assert(root.destroy_vp(0) == hv_status::hw_fault && used[index_for(pa)]);
        }
        fault = failure::none;
        assert(root.destroy_vp(0) == ok && !root.active_vps());
        if (f == failure::ept || f == failure::vpid)
            assert(cores[broken].clears == clears); // the source clear was already acknowledged
        for (bool live : used) assert(!live);
    }
}

int main() {
    start();
    roundtrip();
    rejected();
    for (auto f : {failure::read, failure::clear, failure::ept, failure::vpid}) failure_case(f, 0, 0);
    for (auto f : {failure::ept, failure::vpid, failure::load, failure::host, failure::busy, failure::timeout})
        failure_case(f, 0, 1);
    failure_case(failure::timeout, 1, 1);
    assert(guest.memory()->try_close() && guest.unbind_memory());
    assert(root.close() == ok && host.shutdown_backend() == ok);
    for (unsigned i = 0; i < 2; ++i) {
        cores[i].sess.cpu.active = false;
        assert(backend::unregister_pcpu(i) == ok);
    }
    std::puts("migration (VMX roundtrip, pin, invalidation, timeout retirement, teardown retry): PASS");
}
