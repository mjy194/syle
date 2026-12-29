#include <cassert>
#include <cstdio>
#include <hv/hv.hpp>
#include "../hv/backend/hv_backend.hpp"
#include "../hv/vmx/vp_internal.hpp"
#include "../vm/vm.hpp"
#include "../vmm/quota.hpp"

namespace {
    using namespace syle;
    constexpr auto ok = hv_status::ok;
    struct backend : vmx::backend {
        static hv_status probe(hv_caps &caps) noexcept {
            caps.vendor = hv_vendor::intel_vmx;
            caps.phys_addr_bits = 48;
            caps.has_ept_npt = true;
            return ok;
        }
    };

    // Only privileged instructions and the page allocator are modeled. Each
    // VMCS owns independent fields; VMREAD/VMWRITE only see the selected one.
    struct hardware {
        alignas(4096) uint64_t pages[12][512]{};
        uint64_t fields[12][0x7000]{};
        bool used[12]{};
        uint64_t current{}, refuse_clear{}, host_lstar{0x1010}, override_after_prepare{};
        bool ignore_switch{}, refuse_efer{}, rollback{}, bad_page{}, refuse_free{};
        unsigned enters{};
        vmx_session session{};

        static unsigned index(uint64_t pa) {
            assert(pa && !(pa & 4095) && pa <= 12 * 4096);
            return pa / 4096 - 1;
        }
        uint64_t &field(uint64_t pa, unsigned key) {
            assert(used[index(pa)] && key < 0x7000);
            return fields[index(pa)][key];
        }
        host_ops host() {
            host_ops ops{};
            ops.pages.ctx = this;
            ops.pages.alloc_page = [](void *ctx, uint64_t &pa, void *&va) noexcept {
                auto &h = *static_cast<hardware *>(ctx);
                for (unsigned i = 0; i < 12; ++i) {
                    if (h.used[i]) continue;
                    h.used[i] = true;
                    pa = (i + 1) * 4096;
                    va = h.bad_page ? nullptr : h.pages[i];
                    return true;
                }
                return false;
            };
            ops.pages.try_free_page = [](void *ctx, uint64_t pa, void *) noexcept {
                auto &h = *static_cast<hardware *>(ctx);
                assert(h.used[index(pa)] && h.current != pa);
                if (h.refuse_free) return false;
                h.used[index(pa)] = false;
                return true;
            };
            return ops;
        }
        struct frame {
            vmx::native_entry_ctx native{};
            hardware *hw{};
            uint64_t pa{}, root{}, expected_lstar{};
            unsigned turns{};
        };
        void open() {
            session.cpu.active = true;
            session.caps.physical_bits = 48;
            auto &ops = session.ops;
            ops.context = this;
            ops.read_msr = [](void *, uint32_t id, uint64_t *value) {
                *value = id == 0x487 || id == 0x489 ? UINT64_MAX : 0;
                return true;
            };
            ops.vmclear = [](void *ctx, uint64_t pa) {
                auto &h = *static_cast<hardware *>(ctx);
                if (h.refuse_clear == pa) return false;
                if (h.current == pa) h.current = 0;
                return true;
            };
            ops.vmptrld = [](void *ctx, uint64_t pa) {
                static_cast<hardware *>(ctx)->current = pa;
                return true;
            };
            ops.vmwrite = [](void *ctx, uint32_t key, uint64_t val) {
                auto &h = *static_cast<hardware *>(ctx);
                if (h.refuse_efer && key == vmx::kVmcsEntryControls) {
                    h.rollback = true;
                    return false;
                }
                if (h.rollback && key == vmx::kVmcsGuestEfer) return false;
                h.field(h.current, key) = val;
                return true;
            };
            vmx::session::transport_ops tr{&session, this};
            tr.current_vmcs = [](void *ctx) noexcept { return static_cast<hardware *>(ctx)->current; };
            tr.switch_vmcs = [](void *ctx, uint64_t from, uint64_t to) noexcept {
                auto &h = *static_cast<hardware *>(ctx);
                assert(h.current == from);
                if (!h.ignore_switch) h.current = to;
                return true;
            };
            tr.vmread = [](void *ctx, uint32_t key, uint64_t *out) noexcept {
                auto &h = *static_cast<hardware *>(ctx);
                *out = key == 0x4402 ? 12 : h.field(h.current, key);
                return true;
            };
            tr.xstate_save = [](void *, hv_xstate *xs) noexcept { xs->xcr0 = 1; return true; };
            tr.xstate_load = [](void *, const hv_xstate *, bool) noexcept { return true; };
            tr.read_msr = [](void *ctx, uint32_t key, uint64_t *out) noexcept {
                auto &h = *static_cast<frame *>(ctx)->hw;
                *out = key == vmx::kMsrLstar ? h.host_lstar : 0;
                if (key == vmx::kMsrTscAux && h.override_after_prepare) {
                    h.current = h.override_after_prepare;
                    h.override_after_prepare = 0;
                }
                return true;
            };
            tr.write_msr = [](void *, uint32_t, uint64_t) noexcept { return true; };
            tr.enter_native = [](void *ctx) noexcept {
                auto &f = *static_cast<frame *>(ctx);
                auto &h = *f.hw;
                assert(h.current == f.pa && f.native.resume == (f.turns ? 1u : 0u));
                assert(h.field(f.pa, vmx::kVmcsEptp) == f.root);
                const auto list = h.field(f.pa, vmx::kVmcsEntryMsrLoadAddr);
                assert(list && h.field(f.pa, vmx::kVmcsEntryMsrLoadCount) == 6);
                assert(h.field(f.pa, vmx::kVmcsExitMsrStoreAddr) == list);
                assert(h.field(f.pa, 0x4010) == 6 && h.field(f.pa, 0x2008) == list + 2048);
                auto *msrs = reinterpret_cast<hv_msr_swap_entry *>(h.pages[index(list)]);
                assert(msrs[1].value == f.expected_lstar && msrs[129].value == h.host_lstar);
                msrs[1].value = ++f.expected_lstar;
                ++h.field(f.pa, vmx::kVmcsGuestRip);
                ++f.native.gpr[0];
                f.native.resume = 1;
                ++f.turns;
                ++h.enters;
                return true;
            };
            assert(vmx::backend::register_pcpu(0, tr) == ok);
        }
    } hw;

    struct guest {
        domain d;
        vm machine;
        alignas(4096) uint64_t root[512]{};
        hardware::frame frame{};
        vp *cpu{};
        uint64_t seed{};
        void open(hv &host, ::vmm::quota &mgr, uint64_t id) {
            seed = id * 0x10000;
            const stage2_table_ops tables{
                root, [](void *p, unsigned, uint64_t) noexcept { return reinterpret_cast<uint64_t>(p); },
                [](void *p, uint64_t pa) noexcept { return pa == reinterpret_cast<uint64_t>(p) ? static_cast<uint64_t *>(p) : nullptr; },
                [](void *, uint64_t) noexcept { return true; }};
            const stage2_control_ops controls{
                this, [](void *) noexcept { return true; }, [](void *, uint64_t) noexcept { return true; },
                [](void *) noexcept { return true; }, [](void *) noexcept { return true; }};
            assert(host.create_domain(d, {.intercept_hlt = true}) == ok);
            assert(d.init_slat(48, tables, controls, mgr.policy(id)) == ok);
            assert(machine.bind_memory(d, this) && machine.memory()->pub());
            assert(d.create_vp(0) == ok);
            cpu = d.get_vp(0);
            assert(cpu && cpu->bind_pcpu(0) == ok);
            frame.hw = &hw;
            frame.pa = cpu->vmcs_pa();
            frame.root = hw.field(frame.pa, vmx::kVmcsEptp);
            assert((frame.root & ~UINT64_C(4095)) == reinterpret_cast<uint64_t>(root));
            cpu->on_native_bound(&frame, frame.native.gpr, &frame.native.resume);
            frame.expected_lstar = seed + 0x200;
            assert(cpu->set_msr(vmx::kMsrLstar, frame.expected_lstar) == ok);
            hv_gprs regs{};
            regs.rax = seed;
            regs.rip = seed + 0x100;
            regs.rflags = 2;
            assert(cpu->set_regs(regs) == ok);
        }
        void automatic_list() {
            const hv_msr_swap_entry entry{vmx::kMsrLstar, 0, seed};
            assert(cpu->set_msr_swap_list(&entry, 1, &entry, 1) == ok);
            assert(hw.field(frame.pa, 0x4010) == 0 && hw.field(frame.pa, 0x2008) == 0);
            assert(cpu->set_msr_swap_list(nullptr, 0, nullptr, 0) == ok);
        }
        void check() {
            hv_gprs regs{};
            uint64_t lstar{};
            assert(cpu->get_regs(regs) == ok && regs.rax == seed + frame.turns);
            assert(regs.rip == seed + 0x100 + frame.turns);
            assert(cpu->get_msr(vmx::kMsrLstar, lstar) == ok && lstar == frame.expected_lstar);
        }
        void run() {
            hv_exit ex{};
            ++hw.host_lstar;
            assert(cpu->run(ex) == ok && ex.raw_reason == 12);
            check();
        }
        void close() {
            assert(d.destroy_vp(0) == ok);
            assert(machine.memory()->try_close() && machine.unbind_memory() && d.close() == ok);
        }
    };
}

int main() {
    hw.open();
    hv host;
    ::vmm::quota mgr;
    assert(host.init_backend<backend>(hw.host()) == ok);
    for (unsigned round = 0; round != 3; ++round) {
        guest a, b;
        a.open(host, mgr, 1);
        b.open(host, mgr, 2);
        assert(a.frame.pa != b.frame.pa && a.frame.root != b.frame.root);
        assert(vmx::session::registered(0)->disable() == hv_status::busy);
        hw.ignore_switch = true;
        hv_gprs bad{};
        assert(a.cpu->set_regs(bad) == hv_status::hw_fault);
        assert(hw.current == b.frame.pa && hw.field(hw.current, vmx::kVmcsGuestRip) == b.seed + 0x100);
        hw.ignore_switch = false;
        if (round == 0) {
            a.automatic_list();
            b.automatic_list();
            for (unsigned i = 0; i < 32; ++i) {
                a.run();
                b.run();
                a.check();
                if (i == 8) a.automatic_list();
            }
            // Selection changed after event preparation. Reject the old receipt
            // before calling the native transport, then resume both cleanly.
            hw.override_after_prepare = b.frame.pa;
            hv_exit rejected{};
            assert(a.cpu->run(rejected) == hv_status::hw_fault);
            assert(hw.current == b.frame.pa && hw.enters == 64);
            hv_gprs regs{};
            assert(a.cpu->get_regs(regs) == ok && regs.rax == a.seed + a.frame.turns);
            assert(a.cpu->set_regs(regs) == ok && hw.current == a.frame.pa);
            assert(hw.field(b.frame.pa, vmx::kVmcsGuestRip) == b.seed + 0x100 + b.frame.turns);
            a.run();
            b.run();
            hw.refuse_clear = a.frame.pa;
            assert(a.d.destroy_vp(0) == hv_status::hw_fault);
            assert(hw.current == b.frame.pa && hw.used[hardware::index(a.frame.pa)]);
            b.run();
            hw.refuse_clear = 0;
            a.close();
            assert(hw.current == b.frame.pa && vmx::session::registered(0)->disable() == hv_status::busy);
            b.run();
            b.close();
        } else {
            if (round == 1) {
                hw.bad_page = hw.refuse_free = true;
                const hv_msr_swap_entry entry{vmx::kMsrLstar, 0, 1};
                assert(a.cpu->set_msr_swap_list(&entry, 1, nullptr, 0) == hv_status::hw_fault);
                hw.bad_page = hw.refuse_free = false;
            } else {
                hw.refuse_efer = true;
                assert(a.cpu->set_msr(vmx::kMsrEfer, 1) == hv_status::hw_fault);
                hw.refuse_efer = hw.rollback = false;
            }
            assert(hw.session.quarantined);
            b.close();
            assert(hw.session.quarantined);
            a.close();
            assert(!hw.session.quarantined);
        }
        assert(!hw.current && !host.active_mems());
        for (auto used : hw.used) assert(!used);
    }
    assert(hw.enters == 68);
    hw.session.cpu.active = false;
    assert(vmx::backend::unregister_pcpu(0) == ok && host.shutdown_backend() == ok);
    std::puts("VMX session: two domains, native frames, MSR lists, failed selection and owner cleanup PASS");
}
