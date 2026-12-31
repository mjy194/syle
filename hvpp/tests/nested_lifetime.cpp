#include "../hv/vmx/vp_internal.hpp"
#include "../mach/host_nested.cpp"
#include <cassert>

namespace syle::vmx {
    namespace {
        constexpr uint64_t vmcs01 = 0x4000, vmcs02 = 0x5000, other = 0x6000;
        constexpr uint32_t owner = 1;
        struct machine {
            vmx_session transport{};
            uint32_t current{};
            unsigned clears{}, loads{}, flushes{}, broadcasts{}, allocated{}, released{};
            bool fail_clear{}, fail_restore{}, fail_flush{}, fail_alloc{}, fail_free{}, defer{}, retired{};
            uint64_t pending_token{};
            bool (*pending)(void *) noexcept {};
            void *argument{};
            alignas(4096) unsigned char pages[2][4096]{};

            void complete() {
                assert(pending && !retired);
                current = owner;
                assert(pending(argument));
                current = 0;
                pending = nullptr;
                retired = true;
            }
        } m;

        bool clear(void *, uint64_t pa) noexcept {
            assert(m.current == owner && pa == vmcs02);
            ++m.clears;
            return !m.fail_clear;
        }
        bool select(void *, uint64_t pa) noexcept {
            assert(m.current == owner && (pa == vmcs02 || pa == vmcs01));
            ++m.loads;
            return pa != vmcs01 || !m.fail_restore;
        }
        smp_call_status dispatch(void *, uint32_t pcpu, bool (*fn)(void *) noexcept, void *p, uint64_t id) noexcept {
            assert(pcpu == owner && !m.current && id && !m.pending);
            if (m.defer) {
                m.defer = false;
                m.pending_token = id;
                m.pending = fn;
                m.argument = p;
                return smp_call_status::timed_out_unconfirmed;
            }
            m.current = owner;
            const bool ok = fn(p);
            m.current = 0;
            return ok ? smp_call_status::ok : smp_call_status::failed;
        }
        bool collect(void *, uint32_t pcpu, uint64_t token) noexcept {
            assert(pcpu == owner && token == m.pending_token);
            if (!m.retired) return false;
            m.retired = false;
            return true;
        }
    }

    // Exercise the real VP, session registry and EPT02 tree. Only the privileged
    // operations, remote scheduling, and physical backing are substituted.
    struct nested_test_facade {
        static backend::nested_handle borrow(vp &cpu) { return backend::nested_handle{&cpu}; }
        static void shared_core() {
            // Equal guest EPTP12s on one execution core must retain distinct
            // host roots. Exhaust the pool to detect early or missed releases.
            constexpr auto capacity = domain::kMaxCpus;
            struct backing {
                alignas(4096) unsigned char page[2][4096]{};
                uint64_t base{};
                unsigned live{};
                bool fail{};
            };
            static backing memory[capacity + 1];
            static vp cpus[capacity + 1];
            constexpr uint64_t guest_root = 0x90001e;
            for (unsigned i = 0; i <= capacity; ++i) {
                auto &v = cpus[i];
                v.pcpu_id = owner;
                v.smp.current_pcpu = [](void *) noexcept { return m.current; };
                memory[i].base = 0x200000 + i * 8192;
                v.pages.ctx = &memory[i];
                v.pages.alloc_page = [](void *ctx, uint64_t &pa, void *&va) noexcept {
                    auto &b = *static_cast<backing *>(ctx);
                    const unsigned n = b.live ? 1 : 0;
                    assert(!(b.live & (1u << n)));
                    b.live |= 1u << n;
                    pa = b.base + n * 4096;
                    va = b.page[n];
                    return true;
                };
                v.pages.try_free_page = [](void *ctx, uint64_t pa, void *va) noexcept {
                    auto &b = *static_cast<backing *>(ctx);
                    const auto n = (pa - b.base) / 4096;
                    assert(n < 2 && va == b.page[n] && (b.live & (1u << n)));
                    if (b.fail && !n) return false;
                    b.live &= ~(1u << n);
                    return true;
                };
            }
            static uint64_t flushed;
            const auto saved = m.transport.ops.invept;
            m.transport.ops.invept = [](void *, uint64_t root) {
                assert(m.current == owner);
                flushed = root;
                return true;
            };
            m.current = owner;
            for (unsigned i = 0; i < capacity; ++i) {
                assert(cpus[i].ensure_ept02(guest_root));
                assert(flushed == memory[i].base + 0x1e);
            }
            auto &extra = cpus[capacity];
            assert(!extra.ensure_ept02(guest_root));
            for (unsigned i : {0u, 1u, 0u, 1u}) {
                assert(cpus[i].ensure_ept02(guest_root));
                assert(cpus[i].invalidate_ept02() == hv_status::ok);
                assert(flushed == memory[i].base + 0x1e);
            }
            memory[0].fail = true;
            assert(!cpus[0].destroy_ept02() && memory[0].live == 3);
            assert(!extra.ensure_ept02(guest_root));
            assert(cpus[1].destroy_ept02() && !memory[1].live);
            assert(extra.ensure_ept02(guest_root));
            memory[0].fail = false;
            assert(cpus[0].destroy_ept02() && !memory[0].live);
            assert(cpus[1].ensure_ept02(guest_root));
            assert(extra.destroy_ept02());
            assert(cpus[0].ensure_ept02(guest_root));
            for (unsigned i = capacity; i-- > 0;)
                assert(cpus[i].destroy_ept02() && !memory[i].live);
            for (auto &v : cpus)
                v.pcpu_id = -1;
            m.current = 0;
            m.transport.ops.invept = saved;
        }
        static void check_exit_host() {
            vp cpu;
            cpu.pcpu_id = -1;
            cpu.sregs.efer = 0x800u;
            cpu.sregs.tr.limit = UINT32_MAX;
            cpu.sregs.ldtr.selector = 8;
            auto peek = [](const void *, uint32_t field, uint64_t &v) noexcept {
                switch (field) {
                    case 0x400c: v = 1u << 9; return true;
                    case 0x2c02: v = 0; return true; // Host EFER not loaded by this VM exit.
                    case 0x0c0c: v = 0x40; return true;
                    case 0x0c02: v = 0x10; return true;
                    case 0x6c0a: v = 0xffff800000001000ull; return true;
                    default: return false;
                }
            };
            hv_gprs regs{};
            assert(cpu.restore_l1_host_state_from_vmcs12(nullptr, peek, regs));
            const auto &sr = cpu.sregs;
            assert(sr.efer == 0xd00 && sr.cs.attr == 0xa09b && sr.cs.limit == UINT32_MAX);
            assert(sr.tr.selector == 0x40 && sr.tr.limit == 0x67 && sr.tr.attr == 0x8b);
            assert(sr.tr.base == 0xffff800000001000ull && sr.ldtr.attr == 0x10000 && !sr.ldtr.selector);
            assert(sr.gdt_limit == 0xffff && sr.idt_limit == 0xffff && sr.dr7 == 0x400 && regs.rflags == 2);
        }
        static void test() {
            auto &s = m.transport;
            s.cpu.active = true;
            s.ops.vmclear = clear;
            s.ops.vmptrld = select;
            s.ops.read_msr = [](void *, uint32_t msr, uint64_t *value) {
                *value = msr == 0x487 || msr == 0x489 ? UINT64_MAX : 0;
                return true;
            };
            static uint32_t reject_read{}, reject_write{}, event{};
            session::transport_ops transport{&s};
            transport.vmread = [](void *, uint32_t field, uint64_t *value) noexcept {
                *value = 0;
                return field != reject_read;
            };
            s.ops.vmwrite = [](void *, uint32_t field, uint64_t value) {
                if (field == 0x4016) event = value;
                return !reject_write || field != reject_write;
            };
            s.ops.invept = [](void *, uint64_t) {
                assert(m.current == owner);
                ++m.flushes;
                return true;
            };
            auto &slot = *session::at(owner);
            assert(slot.register_transport(transport) == hv_status::ok);
            shared_core();
            vp cpu;
            cpu.vmcs_pa = vmcs01;
            cpu.eptp = 0x701e;
            cpu.pcpu_id = owner;
            cpu.smp.current_pcpu = [](void *) noexcept { return m.current; };
            cpu.smp.call_on_pcpu = dispatch;
            cpu.smp.is_call_retired = collect;
            cpu.smp.broadcast_invept = [](void *, uint16_t, uint64_t root) noexcept {
                assert(!m.current && root == 0x10001e);
                ++m.broadcasts;
                return !m.fail_flush;
            };
            cpu.pages.alloc_page = [](void *, uint64_t &pa, void *&va) noexcept {
                if (m.fail_alloc) return false;
                assert(m.allocated < 2);
                pa = 0x100000 + m.allocated * 4096;
                va = m.pages[m.allocated++];
                return true;
            };
            cpu.pages.try_free_page = [](void *, uint64_t pa, void *va) noexcept {
                const auto index = (pa - 0x100000) / 4096;
                assert(index < 2 && va == m.pages[index]);
                if (m.fail_free && !index) return false;
                assert(index == m.released);
                ++m.released;
                return true;
            };
            hv_nested_l2_ctx ctx{};
            m.defer = true;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::hw_fault && s.quarantined);
            assert(cpu.drain_l2() == hv_status::busy);
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && !m.clears);
            assert(cpu.enter_l2(0x8000, vmcs02, false, 0) == hv_status::invalid_state);
            m.complete();
            assert(cpu.drain_l2() == hv_status::ok);
            assert(cpu.clear_l2(other) == hv_status::invalid_arg && s.quarantined);
            assert(cpu.sync_l2_ctx(other, ctx) == hv_status::invalid_state);
            s.cpu.active = false;
            assert(slot.unregister_transport() == hv_status::busy);
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined);
            s.cpu.active = true;
            m.fail_clear = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined);
            m.fail_clear = false;
            m.defer = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined);
            const auto before = m.clears;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && m.clears == before);
            m.complete();
            cpu.pcpu_id = -1; // Retained owner survives removal of the public binding.
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && !s.quarantined);
            assert(m.clears == before + 2);
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && m.clears == before + 2);
            cpu.pcpu_id = owner;

            // Even an early staging failure must attempt to restore VMCS01.
            ctx.has_controls = ctx.has_eptp = true;
            ctx.proc_controls2 = 2;
            ctx.eptp = 0x90001e;
            m.fail_alloc = m.fail_restore = true;
            const auto previous = m.loads;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::hw_fault && s.quarantined);
            assert(m.loads == previous + 2 && !m.allocated);
            m.fail_alloc = m.fail_restore = false;
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && !s.quarantined);
            reject_read = 0x401e;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::hw_fault);
            assert(cpu.enter_l2(0x8000, vmcs02, false, 0) == hv_status::invalid_state);
            reject_read = 0;
            ctx.has_entry_intr = true;
            ctx.entry_intr_info = 0x80000041;
            reject_write = 0x401a;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::hw_fault && event == 0);
            assert(cpu.enter_l2(0x8000, vmcs02, false, 0) == hv_status::invalid_state);
            reject_write = 0;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::ok && m.allocated == 2 && m.flushes == 1);
            assert(event == ctx.entry_intr_info);
            uint32_t resume = 1;
            cpu.bind_native_resume(&resume);
            assert(cpu.enter_l2(0x8000, other, false, 0) == hv_status::invalid_state);
            assert(cpu.enter_l2(0x8000, vmcs02, false, 0) == hv_status::ok && resume == 0);
            assert(cpu.clear_l2(vmcs02) == hv_status::busy);
            cpu.running = true;
            assert(cpu.drain_l2() == hv_status::busy && cpu.nested_l2_active() && !resume);
            cpu.running = false;
            assert(cpu.drain_l2() == hv_status::ok && !cpu.nested_l2_active() && resume);
            m.fail_flush = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && !m.released && s.quarantined);
            assert(m.broadcasts == 1 && m.flushes == 1);
            assert(cpu.clear_l2(other) == hv_status::invalid_arg && !m.released);
            m.fail_flush = false;
            m.fail_free = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined && m.released == 0);
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined && m.released == 0);
            m.fail_free = false;
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && !s.quarantined);
            assert(m.broadcasts == 2 && m.released == 2);
            m.allocated = m.released = 0;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::ok && m.allocated == 2);
            m.fail_free = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && m.released == 0);
            m.fail_free = false;
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && m.released == 2 && !s.quarantined);
            const auto broadcast = cpu.smp.broadcast_invept;
            cpu.smp.broadcast_invept = nullptr;
            m.allocated = m.released = 0;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::ok);
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && s.quarantined && !m.released);
            cpu.smp.broadcast_invept = broadcast;
            m.fail_free = true;
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && m.released == 0);
            m.fail_free = false;
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && m.released == 2 && !s.quarantined);

            // A malformed allocation cannot hold an intrusive retry record.
            // Keep its original receipt outside the page until release succeeds.
            cpu.pages.alloc_page = [](void *, uint64_t &pa, void *&va) noexcept {
                pa = 0x100001;
                va = nullptr;
                return true;
            };
            cpu.pages.try_free_page = [](void *, uint64_t pa, void *va) noexcept {
                assert(pa == 0x100001 && !va);
                ++m.released;
                return !m.fail_free;
            };
            m.released = 0;
            m.fail_free = true;
            assert(cpu.sync_l2_ctx(vmcs02, ctx) == hv_status::hw_fault && m.released == 1);
            assert(cpu.clear_l2(vmcs02) == hv_status::hw_fault && m.released == 2 && s.quarantined);
            m.fail_free = false;
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && m.released == 3 && !s.quarantined);
            // A transport may acknowledge a switch while still selecting a peer.
            // Reject before the first VMWRITE and retain the owner for cleanup.
            s.cpu.active = false;
            assert(slot.unregister_transport() == hv_status::ok);
            transport.current_vmcs = [](void *) noexcept -> uint64_t { return vmcs01; };
            transport.switch_vmcs = [](void *, uint64_t, uint64_t) noexcept { return true; };
            s.ops.vmwrite = [](void *, uint32_t, uint64_t) { assert(false); return false; };
            s.cpu.active = true;
            assert(slot.register_transport(transport) == hv_status::ok);
            assert(cpu.sync_l2_ctx(vmcs02, {}) == hv_status::hw_fault && s.quarantined);
            assert(cpu.clear_l2(vmcs02) == hv_status::ok && !s.quarantined);
            s.cpu.active = false;
            assert(slot.unregister_transport() == hv_status::ok);
            cpu.vmcs_pa = 0;
            cpu.eptp = 0;
            cpu.pcpu_id = -1;
        }
    };
}

namespace syle::mach::detail_rt {
    namespace {
        struct borrower final : vp {
            uint32_t index{}, clears{};
            bool running{}, reject_clear{};
            uint32_t vcpu_id() const noexcept override { return index; }
            bool nested_l2_active() const noexcept override { return running; }
            hv_status clear_nested_l2_vmcs(uint64_t pa) noexcept override {
                assert(pa == 4096u * (index + 1));
                ++clears;
                return reject_clear ? hv_status::hw_fault : hv_status::ok;
            }
        } cpus[kMaxRuntimeVcpus];
        alignas(4096) unsigned char backing[kMaxRuntimeVcpus][4096];
        bool used[kMaxRuntimeVcpus]{}, fail_first{};
    }
    bool krnl_host_alloc_page(void *, uint64_t &hpa, void *&va) noexcept {
        for (unsigned i = 0; i < kMaxRuntimeVcpus; ++i) {
            if (used[i]) continue;
            used[i] = true;
            hpa = 4096u * (i + 1);
            va = backing[i];
            return true;
        }
        return false;
    }
    bool krnl_host_try_free_page(void *, uint64_t hpa, void *va) noexcept {
        const auto index = hpa / 4096u - 1;
        assert(index < kMaxRuntimeVcpus && used[index] && va == backing[index]);
        if (index == 0 && fail_first) return false;
        used[index] = false;
        return true;
    }
    void grant_test() {
        umach_kernel_runtime rt{};
        vmx::vp owner;
        borrower wrong;
        for (unsigned round = 0; round < 4; ++round) {
            for (unsigned i = 0; i < kMaxRuntimeVcpus; ++i) {
                auto &grant = grant_at(rt, i);
                assert(!grant.arch && !grant.borrower && !grant.pa && !used[i]);
                cpus[i].index = i;
                grant.borrower = &cpus[i];
                grant.arch = vmx::nested_test_facade::borrow(owner);
                uint64_t pa{};
                void *va{};
                assert(acquire_vmcs02(&grant, pa, va) && va == backing[i]);
                assert(!acquire_vmcs02(&grant, pa, va));
            }
            assert(!krnl_nested_release_all_l2_vmcs(rt));
            assert(!krnl_nested_clear_vcpu_l2_vmcs(rt, 0, wrong) && !wrong.clears);
            cpus[0].running = true;
            assert(!krnl_nested_clear_vcpu_l2_vmcs(rt, 0, cpus[0]));
            cpus[0].running = false;
            cpus[0].reject_clear = true;
            assert(!krnl_nested_clear_vcpu_l2_vmcs(rt, 0, cpus[0]));
            for (unsigned i = kMaxRuntimeVcpus; i > 1; --i)
                assert(krnl_nested_clear_vcpu_l2_vmcs(rt, i - 1, cpus[i - 1]));
            assert(!krnl_nested_release_all_l2_vmcs(rt) && used[0]);
            cpus[0].reject_clear = false;
            assert(krnl_nested_clear_vcpu_l2_vmcs(rt, 0, cpus[0]));
            assert(krnl_nested_clear_vcpu_l2_vmcs(rt, 0, cpus[0]));
            assert(cpus[0].clears == 2 * (round + 1));
            fail_first = true;
            assert(!krnl_nested_release_all_l2_vmcs(rt) && used[0]);
            fail_first = false;
            assert(krnl_nested_release_all_l2_vmcs(rt) && !used[0]);
        }
    }
}

int main() {
    syle::vmx::nested_test_facade::check_exit_host();
    syle::vmx::nested_test_facade::test();
    syle::mach::detail_rt::grant_test();
}
