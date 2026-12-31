#include <cassert>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <hv/hv.hpp>

#include "../hv/backend/hv_backend.hpp"
#include "../hv/backend/l2_ctx.hpp"
#include "../hv/slat.hpp"
#include "../hv/vmx/nested/nested_ept.h"
#include "../hv/vmx/nested/nested_vmx.h"

struct test_native_ctx {
        uint64_t gpr[15]{};
        uint32_t resume{};
        volatile uint64_t *fault_slot{};
};

#include "../hv/svm/svm_backend.hpp"
#include "../hv/svm/svm_nested_engine.hpp"
#include "../hv/vmx/session.hpp"
#include "../hv/vmx/vmx_backend.hpp"
extern "C" {
#include "../hv/vmx/hw/vmx_ctx.hpp"
}

// White-box checks for the typed MMU and CPU pin accounting use the actual
// HVM lifecycle methods. No standalone slot is compiled into production.
namespace syle::detail {
    struct domain_core_test_access {
            using memory = domain::slat;
            static void simulate_backend_loss(hv &host) noexcept { host.retire_dispatch(); }

            static bool is_vmclear(bool (*fn)(void *) noexcept, void *ctx, uint32_t target) noexcept {
                if (fn != &vmx::vp::vmclear_call_fn)
                    return false;
                assert(static_cast<vmx::vp *>(ctx)->remote_call.pcpu_id == target);
                return true;
            }

            // Run last. Token exhaustion is permanent even after a vCPU is recreated.
            static void test_dispatch_tokens() {
                vmx::vp a{}, b{};
                struct trace {
                    uint64_t previous{};
                    unsigned calls{};
                } seen;
                host_ops ops{};
                ops.smp.ctx = &seen;
                ops.smp.current_pcpu = [](void *) noexcept { return 0u; };
                ops.smp.call_on_pcpu = [](void *raw, uint32_t target, bool (*fn)(void *) noexcept,
                                          void *ctx, uint64_t token) noexcept {
                    auto &t = *static_cast<trace *>(raw);
                    assert(target == 1u && token > t.previous && token <= UINT64_MAX / 2u);
                    t.previous = token;
                    ++t.calls;
                    return fn(ctx) ? smp_call_status::ok : smp_call_status::failed;
                };
                auto invoke = [](vmx::vp &cpu, uint32_t id) {
                    return cpu.run_on_pcpu(id, [](void *) noexcept { return true; }, &cpu);
                };
                vmx::vp *sequence[]{&a, &b, &a};
                for (auto *cpu : sequence) {
                    assert(cpu->init(cpu == &a ? 0u : 1u, 0x1000u) == hv_status::ok);
                    cpu->set_host(ops);
                    assert(invoke(*cpu, 1u) == hv_status::ok);
                    assert(cpu->destroy() == hv_status::ok);
                }
                assert(seen.calls == 3u);
                __atomic_store_n(&vmx::vp::last_call_token, UINT64_MAX / 2u - 1u, __ATOMIC_RELAXED);
                assert(a.init(0u, 0x1000u) == hv_status::ok && b.init(1u, 0x1000u) == hv_status::ok);
                a.set_host(ops);
                b.set_host(ops);
                assert(invoke(a, 1u) == hv_status::ok && seen.previous == UINT64_MAX / 2u);
                assert(invoke(b, 1u) == hv_status::invalid_state);
                assert(invoke(a, 1u) == hv_status::invalid_state);
                assert(invoke(b, 0u) == hv_status::ok && seen.calls == 4u);
                assert(a.destroy() == hv_status::ok && b.destroy() == hv_status::ok);
            }

            static vp &cpu(void *storage) noexcept {
                return domain::placed_cpu(storage);
            }

            static hv_status make(const hv &owner, memory &mem, uint32_t id, void *storage, uintptr_t &mem_id,
                                  bool &occupied) noexcept {
                return domain::create_cpu_record(owner, mem, id, storage, mem_id, occupied);
            }

            static hv_status release(memory &mem, void *storage, uintptr_t &mem_id, bool &occupied) noexcept {
                return domain::release_cpu_record(mem, storage, mem_id, occupied);
            }

            template <class Backend>
            static bool is_backend(const hv &owner) noexcept {
                return owner._ready && owner._cpu_factory == &hv::make_cpu_impl<Backend>;
            }
    };
}  // namespace syle::detail

namespace syle::test {
    using memory_fixture = detail::domain_core_test_access::memory;

    class cpu_fixture final {
        public:
            cpu_fixture() noexcept = default;

            ~cpu_fixture() noexcept {
                if (_occupied)
                    __builtin_trap();
            }

            cpu_fixture(const cpu_fixture &) = delete;
            cpu_fixture &operator=(const cpu_fixture &) = delete;

            [[nodiscard]] bool active() const noexcept {
                return _occupied;
            }

            [[nodiscard]] explicit operator bool() const noexcept {
                return active();
            }

            [[nodiscard]] vp &cpu() noexcept {
                if (!active())
                    __builtin_trap();
                return detail::domain_core_test_access::cpu(_storage);
            }

            [[nodiscard]] vp *operator->() noexcept {
                return &cpu();
            }

            [[nodiscard]] vp &operator*() noexcept {
                return cpu();
            }

            [[nodiscard]] hv_status make(const hv &owner, uint32_t id, memory_fixture &mem) noexcept {
                return detail::domain_core_test_access::make(owner, mem, id, _storage, _mem_id, _occupied);
            }

            template <class Backend>
            [[nodiscard]] hv_status make_as(const hv &owner, uint32_t id, memory_fixture &mem) noexcept {
                if (!detail::domain_core_test_access::is_backend<Backend>(owner))
                    return hv_status::invalid_state;
                return make(owner, id, mem);
            }

            [[nodiscard]] hv_status destroy(memory_fixture &mem) noexcept {
                return detail::domain_core_test_access::release(mem, _storage, _mem_id, _occupied);
            }

        private:
            alignas(detail::kDomainVpBackingAlign) std::byte _storage[detail::kDomainVpBackingBytes]{};
            uintptr_t _mem_id{};
            bool _occupied{};
    };
}  // namespace syle::test

namespace {

    struct mock_backend_counters {
            uint32_t probed{};
            uint32_t enabled_pcpus{};
            uint32_t disabled_pcpus{};
            uint32_t mmu_inits{};
            uint32_t mmu_destroys{};
            uint32_t fail_mmu_destroys{};
            uint32_t mmu_maps{};
            uint32_t mmu_unmaps{};
            uint32_t mmu_protects{};
            uint32_t mmu_flushes{};
            uint32_t cpu_inits{};
            uint32_t cpu_destroys{};
            uint32_t cpu_state_dtors{};
            uint32_t cpu_binds{};
            uint32_t cpu_unbinds{};
            uint32_t cpu_runs{};
            bool fail_next_unbind{};
    };

    mock_backend_counters g_mock{};

    template <syle::hv_vendor Vendor, uint64_t TokenBits>
    struct mock_backend_base {
            static constexpr syle::hv_vendor vendor = Vendor;

            struct cpu_state {
                    uint32_t vcpu_id{};
                    int32_t pcpu_id{-1};
                    uint64_t root_token{};
                    syle::hv_gprs gprs{};
                    syle::hv_sregs sregs{};
                    syle::hv_cpu_controls controls{};
                    syle::hv_event pending_event{};
                    bool has_pending_event{};
                    bool irq_window{};
                    uint64_t msr_value{};

                    ~cpu_state() noexcept {
                        ++g_mock.cpu_state_dtors;
                    }
            };

            static syle::hv_status probe(syle::hv_caps &caps) noexcept {
                ++g_mock.probed;
                caps.vendor = vendor;
                caps.max_pcpus = 8;
                caps.phys_addr_bits = 48;
                caps.has_ept_npt = true;
                caps.has_vpid_asid = true;
                caps.has_nested = true;
                return syle::hv_status::ok;
            }

            static syle::hv_status enable_pcpu(uint32_t) noexcept {
                ++g_mock.enabled_pcpus;
                return syle::hv_status::ok;
            }

            static syle::hv_status disable_pcpu(uint32_t) noexcept {
                ++g_mock.disabled_pcpus;
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_init(const syle::host_ops &, const syle::hv_caps &, uint16_t space_id,
                                            uint64_t &root_pa, uint64_t &root_token) noexcept {
                ++g_mock.mmu_inits;
                root_pa = (static_cast<uint64_t>(space_id) + 16u) << 12;
                root_token = root_pa | TokenBits;
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_destroy(uint64_t) noexcept {
                ++g_mock.mmu_destroys;
                if (g_mock.fail_mmu_destroys > 0) {
                    --g_mock.fail_mmu_destroys;
                    return syle::hv_status::hw_fault;
                }
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_map(uint64_t, uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
                ++g_mock.mmu_maps;
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_unmap(uint64_t, uint64_t, uint64_t) noexcept {
                ++g_mock.mmu_unmaps;
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_protect(uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
                ++g_mock.mmu_protects;
                return syle::hv_status::ok;
            }

            static syle::hv_status mmu_flush(uint16_t, uint64_t) noexcept {
                ++g_mock.mmu_flushes;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_init(cpu_state &cpu, uint32_t id, uint64_t root_token) noexcept {
                ++g_mock.cpu_inits;
                cpu.vcpu_id = id;
                cpu.pcpu_id = -1;
                cpu.root_token = root_token;
                cpu.gprs = {};
                cpu.sregs = {};
                cpu.controls = {};
                cpu.pending_event = {};
                cpu.has_pending_event = false;
                cpu.irq_window = false;
                cpu.msr_value = 0;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_destroy(cpu_state &cpu) noexcept {
                ++g_mock.cpu_destroys;
                cpu.pcpu_id = -1;
                cpu.root_token = 0;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_bind(cpu_state &cpu, uint32_t pcpu) noexcept {
                ++g_mock.cpu_binds;
                cpu.pcpu_id = static_cast<int32_t>(pcpu);
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_unbind(cpu_state &cpu) noexcept {
                ++g_mock.cpu_unbinds;
                if (g_mock.fail_next_unbind) {
                    g_mock.fail_next_unbind = false;
                    return syle::hv_status::hw_fault;
                }
                cpu.pcpu_id = -1;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_get_regs(cpu_state &cpu, syle::hv_gprs &out) noexcept {
                out = cpu.gprs;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_set_regs(cpu_state &cpu, const syle::hv_gprs &in) noexcept {
                cpu.gprs = in;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_get_sregs(cpu_state &cpu, syle::hv_sregs &out) noexcept {
                out = cpu.sregs;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_set_sregs(cpu_state &cpu, const syle::hv_sregs &in) noexcept {
                cpu.sregs = in;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_get_msr(cpu_state &cpu, uint32_t, uint64_t &val) noexcept {
                val = cpu.msr_value;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_set_msr(cpu_state &cpu, uint32_t, uint64_t val) noexcept {
                cpu.msr_value = val;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_set_controls(cpu_state &cpu, const syle::hv_cpu_controls &ctrl) noexcept {
                cpu.controls = ctrl;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_inject_event(cpu_state &cpu, const syle::hv_event &ev) noexcept {
                cpu.pending_event = ev;
                cpu.has_pending_event = true;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept {
                cpu.irq_window = enable;
                return syle::hv_status::ok;
            }

            static syle::hv_status cpu_run(cpu_state &cpu, syle::hv_exit &out) noexcept {
                ++g_mock.cpu_runs;
                out = {};
                if (cpu.irq_window) {
                    cpu.irq_window = false;
                    out.reason = syle::exit_reason::irq_window;
                    return syle::hv_status::ok;
                }
                if (cpu.has_pending_event) {
                    out.reason = syle::exit_reason::ext_irq;
                    out.qual = cpu.pending_event.vector;
                    cpu.has_pending_event = false;
                    return syle::hv_status::ok;
                }
                out.reason = syle::exit_reason::cpuid;
                out.insn_len = 2;
                return syle::hv_status::ok;
            }
    };

    using mock_vmx_backend = mock_backend_base<syle::hv_vendor::intel_vmx, 0x1eu>;
    using mock_svm_backend = mock_backend_base<syle::hv_vendor::amd_svm, 0x0u>;

    static_assert(syle::detail::hv_backend<mock_vmx_backend>);
    static_assert(syle::detail::hv_backend<mock_svm_backend>);
    static_assert(syle::detail::hv_backend<syle::vmx::backend>);
    static_assert(syle::detail::hv_backend<syle::svm::backend>);

    void test_mock_backend_and_shared_hvmem() {
        g_mock = {};
        syle::hv host_hv{};
        syle::host_ops ops{};
        ops.smp.pcpu_count = [](void *) noexcept -> uint32_t {
            return 4u;
        };
        assert(!ops.has_iommu);
        ops.has_iommu = true;

        assert(!host_hv.is_ready());
        // Cannot init slat before host_hv is ready.
        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 7u) == syle::hv_status::invalid_state);

        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        ops.has_iommu = false; // This generation owns its capability snapshot.
        assert(host_hv.caps().has_iommu && host_hv.host().has_iommu);
        // Re-entrant init_backend must be rejected with busy.
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::busy);
        assert(host_hv.is_ready());
        assert(host_hv.caps().vendor == syle::hv_vendor::intel_vmx);
        assert(host_hv.caps().max_pcpus == 4u);
        assert(g_mock.probed == 1u);

        assert(host_hv.enable_on_cpu(0) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(1) == syle::hv_status::ok);
        assert(g_mock.enabled_pcpus == 2u);

        // Single per-VM slat initialized directly (no make_mem), shared across 2 vCPUs.
        assert(!mem.valid());
        assert(mem.init(host_hv, 7u) == syle::hv_status::ok);
        assert(mem.valid() && mem.bound_to(host_hv));
        assert(mem.space_id() == 7u);
        assert(mem.root_token() == (mem.root_pa() | 0x1eu));

        // Legacy backing API must be mutually exclusive with active Stage-2 mode.

        // Alignment and 64-bit wraparound checks.
        assert(mem.map(0x1001u, 0x2000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::invalid_arg);
        assert(mem.map(0xfffffffffffff000ull, 0x2000u, 0x2000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_arg);
        assert(mem.map(0x1000u, 0xfffffffffffff000ull, 0x2000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_arg);
        assert(mem.unmap(0xfffffffffffff000ull, 0x2000u) == syle::hv_status::invalid_arg);
        assert(mem.protect(0xfffffffffffff000ull, 0x2000u, {1, 0, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_arg);

        assert(mem.map(0x1000u, 0x2000u, 0x4000u, {1, 1, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(mem.protect(0x1000u, 0x4000u, {1, 0, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(mem.flush() == syle::hv_status::ok);
        assert(mem.unmap(0x1000u, 0x4000u) == syle::hv_status::ok);

        // Zero raw vp* pointers: the host fixture uses the real HVM record lifecycle.
        syle::test::cpu_fixture cpu0{};
        syle::test::cpu_fixture cpu1{};
        assert(!cpu0.active() && !cpu1.active());

        assert(cpu0.make(host_hv, 0u, mem) == syle::hv_status::ok);
        assert(cpu0.active());
        // Re-using an occupied slot must be rejected with busy.
        assert(cpu0.make(host_hv, 99u, mem) == syle::hv_status::busy);

        assert(cpu1.make(host_hv, 1u, mem) == syle::hv_status::ok);
        assert(cpu0->vcpu_id() == 0u && cpu1->vcpu_id() == 1u);
        assert(cpu0->bound_pcpu() == -1);

        // Must bind to a pCPU before running.
        syle::hv_exit ex{};
        assert(cpu0->run(ex) == syle::hv_status::not_bound);

        // Bind and migrate across pCPUs (auto-unbinds previous pCPU).
        assert(cpu0->bind_pcpu(0u) == syle::hv_status::ok);
        assert(cpu0->bound_pcpu() == 0);
        assert(cpu0->bind_pcpu(2u) == syle::hv_status::ok);
        assert(cpu0->bound_pcpu() == 2);
        assert(g_mock.cpu_binds == 2u && g_mock.cpu_unbinds == 1u);

        // Registers, sregs, MSRs, controls, event injection, IRQ window.
        syle::hv_gprs gprs{};
        gprs.rax = 0x11223344ull;
        gprs.rip = 0xfffffff0ull;
        assert(cpu0->set_regs(gprs) == syle::hv_status::ok);
        syle::hv_gprs got_gprs{};
        assert(cpu0->get_regs(got_gprs) == syle::hv_status::ok);
        assert(got_gprs.rax == 0x11223344ull && got_gprs.rip == 0xfffffff0ull);

        syle::hv_sregs sregs{};
        sregs.cr0 = 0x80050033ull;
        sregs.cr3 = 0x100000ull;
        sregs.tr.attr = 0x10000u;
        assert(cpu0->set_sregs(sregs) == syle::hv_status::ok);
        syle::hv_sregs got_sregs{};
        assert(cpu0->get_sregs(got_sregs) == syle::hv_status::ok);
        assert(got_sregs.cr0 == 0x80050033ull && got_sregs.cr3 == 0x100000ull && got_sregs.tr.attr == 0x10000u);

        assert(cpu0->set_msr(0xc0000082u, 0xffffffff80001000ull) == syle::hv_status::ok);
        uint64_t msr_val = 0;
        assert(cpu0->get_msr(0xc0000082u, msr_val) == syle::hv_status::ok);
        assert(msr_val == 0xffffffff80001000ull);

        syle::hv_cpu_controls ctrl{};
        ctrl.intercept_io = true;
        ctrl.intercept_cpuid = true;
        assert(cpu0->set_controls(ctrl) == syle::hv_status::ok);

        assert(cpu0->request_irq_window(true) == syle::hv_status::ok);
        assert(cpu0->run(ex) == syle::hv_status::ok);
        assert(ex.reason == syle::exit_reason::irq_window);

        syle::hv_event ev{};
        ev.type = syle::event_type::ext_irq;
        ev.vector = 0x42u;
        assert(cpu0->inject_event(ev) == syle::hv_status::ok);
        assert(cpu0->run(ex) == syle::hv_status::ok);
        assert(ex.reason == syle::exit_reason::ext_irq && ex.qual == 0x42u);

        assert(cpu0->run(ex) == syle::hv_status::ok);
        assert(ex.reason == syle::exit_reason::cpuid && ex.insn_len == 2u);

        // Stage-2 address space cannot be destroyed while vCPUs still borrow it.
        assert(mem.active_vcpus() == 2u);
        assert(mem.destroy(host_hv) == syle::hv_status::busy);
        assert(mem.valid() && host_hv.active_mems() == 1u);

        // Failure-retention + quarantine contract: if cpu_unbind fails during destroy(), retain ownership,
        // slot occupancy, and slat borrow, and isolate cpu0 to cleanup-only (destroy retry) state!
        g_mock.fail_next_unbind = true;
        assert(cpu0.destroy(mem) == syle::hv_status::hw_fault);
        assert(cpu0.active() && cpu0->quarantined() && cpu0->bound_pcpu() == 2 && mem.active_vcpus() == 2u);
        assert(cpu0->run(ex) == syle::hv_status::invalid_state);
        assert(cpu0->bind_pcpu(0u) == syle::hv_status::invalid_state);
        assert(cpu0->unbind_pcpu() == syle::hv_status::invalid_state);
        assert(cpu0->set_regs(gprs) == syle::hv_status::invalid_state);
        assert(cpu0->set_controls(ctrl) == syle::hv_status::invalid_state);
        assert(cpu0->inject_event(ev) == syle::hv_status::invalid_state);
        assert(cpu0->request_irq_window(true) == syle::hv_status::invalid_state);
        assert(mem.destroy(host_hv) == syle::hv_status::busy);
        assert(g_mock.cpu_destroys == 0u && g_mock.cpu_state_dtors == 0u);

        // Retry destroy() once unbind succeeds: frees cpu0, runs cpu_state destructor, and releases borrow.
        assert(cpu0.destroy(mem) == syle::hv_status::ok);
        assert(!cpu0.active() && mem.active_vcpus() == 1u);
        assert(g_mock.cpu_destroys == 1u && g_mock.cpu_state_dtors == 1u);
        assert(mem.destroy(host_hv) == syle::hv_status::busy);

        // Reuse freed slot cleanly.
        assert(cpu0.make(host_hv, 2u, mem) == syle::hv_status::ok);
        assert(cpu0.active() && cpu0->vcpu_id() == 2u && mem.active_vcpus() == 2u);
        assert(cpu0.destroy(mem) == syle::hv_status::ok);
        assert(cpu1.destroy(mem) == syle::hv_status::ok);
        assert(!cpu0.active() && !cpu1.active() && mem.active_vcpus() == 0u);
        assert(g_mock.cpu_destroys == 3u && g_mock.cpu_state_dtors == 3u);

        // Normal shutdown refuses live roots. Inject abrupt dispatch loss separately
        // to exercise cleanup via the captured old-generation operations.
        assert(host_hv.disable_on_cpu(1) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0) == syle::hv_status::ok);
        assert(host_hv.caps().has_iommu);
        const uint64_t epoch1 = host_hv.backend_epoch();
        assert(epoch1 > 0u && host_hv.active_mems() == 1u);
        assert(host_hv.shutdown_backend() == syle::hv_status::busy);
        assert(host_hv.backend_epoch() == epoch1 && host_hv.caps().has_iommu && mem.bound_to(host_hv));
        syle::detail::domain_core_test_access::simulate_backend_loss(host_hv);
        assert(!host_hv.is_ready() && host_hv.backend_epoch() == 0u);
        assert(!host_hv.caps().has_iommu && !host_hv.host().has_iommu);
        assert(!mem.bound_to(host_hv));
        assert(cpu0.make(host_hv, 0u, mem) == syle::hv_status::invalid_state);
        assert(cpu0.make_as<mock_vmx_backend>(host_hv, 0u, mem) == syle::hv_status::invalid_state);

        // Restart backend on the same hv instance -> strictly newer generation.
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        assert(host_hv.backend_epoch() > epoch1);
        assert(!host_hv.caps().has_iommu);
        assert(!mem.bound_to(host_hv));
        assert(cpu0.make(host_hv, 0u, mem) == syle::hv_status::invalid_arg);
        assert(cpu0.make_as<mock_vmx_backend>(host_hv, 0u, mem) == syle::hv_status::invalid_arg);

        // Same-epoch fallible mmu_destroy: failure must quarantine the root (cleanup-only)
        // so bound_to(), vCPU factories, and map/unmap/protect/flush all fail closed while
        // root_pa and host_hv.active_mems() are retained until retry succeeds.
        syle::test::memory_fixture qmem{};
        assert(qmem.init(host_hv, 9u) == syle::hv_status::ok);
        assert(qmem.valid() && !qmem.stage2_quarantined() && qmem.bound_to(host_hv));
        assert(host_hv.active_mems() == 2u);

        g_mock.fail_mmu_destroys = 1u;
        assert(qmem.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(qmem.stage2_quarantined() && !qmem.valid() && !qmem.closed() && qmem.root_pa() != 0u);
        assert(!qmem.bound_to(host_hv));
        assert(host_hv.active_mems() == 2u && g_mock.mmu_destroys == 1u);
        assert(cpu0.make(host_hv, 0u, qmem) == syle::hv_status::invalid_arg);
        assert(cpu0.make_as<mock_vmx_backend>(host_hv, 0u, qmem) == syle::hv_status::invalid_arg);
        assert(qmem.map(0x1000u, 0x200000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_state);
        assert(qmem.protect(0x1000u, 0x1000u, {1, 0, 0, syle::mem_cache_type::wb}) == syle::hv_status::invalid_state);
        assert(qmem.unmap(0x1000u, 0x1000u) == syle::hv_status::invalid_state);
        assert(qmem.flush() == syle::hv_status::invalid_state);
        assert(qmem.init(host_hv, 9u) == syle::hv_status::invalid_state);

        // Cleanup retry succeeds and clears quarantine + releases host_hv active_mems.
        assert(qmem.destroy(host_hv) == syle::hv_status::ok);
        assert(!qmem.stage2_quarantined() && !qmem.valid() && qmem.closed() && qmem.root_pa() == 0u);
        assert(host_hv.active_mems() == 1u && g_mock.mmu_destroys == 2u);

        // Old-generation fallible mmu_destroy: failure quarantines and retains root + active_mems for retry.
        g_mock.fail_mmu_destroys = 1u;
        assert(mem.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(mem.stage2_quarantined() && !mem.valid() && !mem.closed() && mem.root_pa() != 0u);
        assert(host_hv.active_mems() == 1u && g_mock.mmu_destroys == 3u);

        // Retry deferred cleanup of old-generation slat succeeds cleanly against its owning hv.
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(!mem.stage2_quarantined() && !mem.valid() && mem.closed() && host_hv.active_mems() == 0u);
        assert(g_mock.mmu_destroys == 4u);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_dual_hv_instance_isolation() {
        g_mock = {};
        // Two independent hv instances simultaneously (VMX + SVM mock backends) must not interfere.
        syle::hv vmx_hv{};
        syle::hv svm_hv{};
        syle::host_ops ops{};
        assert(vmx_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        assert(svm_hv.init_backend<mock_svm_backend>(ops) == syle::hv_status::ok);
        assert(vmx_hv.vendor() == syle::hv_vendor::intel_vmx);
        assert(svm_hv.vendor() == syle::hv_vendor::amd_svm);

        syle::test::memory_fixture vmx_mem{};
        syle::test::memory_fixture svm_mem{};
        assert(vmx_mem.init(vmx_hv, 3u) == syle::hv_status::ok);
        assert(svm_mem.init(svm_hv, 4u) == syle::hv_status::ok);
        assert(vmx_mem.bound_to(vmx_hv) && !vmx_mem.bound_to(svm_hv));
        assert(svm_mem.bound_to(svm_hv) && !svm_mem.bound_to(vmx_hv));
        assert(vmx_mem.root_token() == (vmx_mem.root_pa() | 0x1eu));
        assert(svm_mem.root_token() == svm_mem.root_pa());

        assert(vmx_mem.map(0x0u, 0x100000u, 0x200000u, {1, 1, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(svm_mem.map(0x0u, 0x400000u, 0x200000u, {1, 1, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(vmx_mem.flush() == syle::hv_status::ok);
        assert(svm_mem.flush() == syle::hv_status::ok);

        syle::test::cpu_fixture vmx_cpu{};
        syle::test::cpu_fixture svm_cpu{};
        // Cross-hv / cross-backend slat and mismatched typed factory must be rejected.
        assert(svm_cpu.make(svm_hv, 0u, vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_cpu.make(vmx_hv, 0u, svm_mem) == syle::hv_status::invalid_arg);
        assert(svm_cpu.make_as<mock_svm_backend>(svm_hv, 0u, vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_cpu.make_as<mock_svm_backend>(vmx_hv, 0u, vmx_mem) == syle::hv_status::invalid_state);

        assert(vmx_cpu.make_as<mock_vmx_backend>(vmx_hv, 0u, vmx_mem) == syle::hv_status::ok);
        assert(svm_cpu.make(svm_hv, 0u, svm_mem) == syle::hv_status::ok);
        assert(vmx_cpu->backend_vendor() == syle::hv_vendor::intel_vmx);
        assert(svm_cpu->backend_vendor() == syle::hv_vendor::amd_svm);
        assert(vmx_cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(svm_cpu->bind_pcpu(1u) == syle::hv_status::ok);

        syle::hv_exit ex{};
        assert(vmx_cpu->run(ex) == syle::hv_status::ok && ex.reason == syle::exit_reason::cpuid);
        assert(svm_cpu->run(ex) == syle::hv_status::ok && ex.reason == syle::exit_reason::cpuid);

        // Destroying a vCPU slot against a non-owning slat must fail-closed and retain borrow.
        assert(vmx_cpu.destroy(svm_mem) == syle::hv_status::invalid_arg);
        assert(svm_cpu.destroy(vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_cpu.active() && svm_cpu.active());
        assert(vmx_mem.active_vcpus() == 1u && svm_mem.active_vcpus() == 1u);
        assert(vmx_cpu.destroy(vmx_mem) == syle::hv_status::ok);
        assert(svm_cpu.destroy(svm_mem) == syle::hv_status::ok);
        assert(vmx_mem.active_vcpus() == 0u && svm_mem.active_vcpus() == 0u);
        // Destroying slat against a non-owning hv must fail-closed and retain ownership.
        assert(vmx_mem.destroy(svm_hv) == syle::hv_status::invalid_arg);
        assert(svm_mem.destroy(vmx_hv) == syle::hv_status::invalid_arg);
        assert(vmx_mem.valid() && svm_mem.valid());
        assert(vmx_hv.active_mems() == 1u && svm_hv.active_mems() == 1u);
        assert(vmx_mem.destroy(vmx_hv) == syle::hv_status::ok);
        assert(svm_mem.destroy(svm_hv) == syle::hv_status::ok);
        assert(vmx_hv.active_mems() == 0u && svm_hv.active_mems() == 0u);
        assert(vmx_hv.shutdown_backend() == syle::hv_status::ok);
        assert(svm_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_cross_lifetime_same_address_epoch_isolation() {
        g_mock = {};
        alignas(syle::hv) unsigned char storage[sizeof(syle::hv)]{};
        syle::host_ops ops{};

        auto *hv1 = new (storage, syle::detail::placement_tag{}) syle::hv();
        assert(hv1->init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        const uint64_t epoch1 = hv1->backend_epoch();
        assert(epoch1 > 0u);
        assert(hv1->shutdown_backend() == syle::hv_status::ok);
        hv1->~hv();

        // Reconstruct a brand-new hv at the exact same address: epoch must never reset or collide.
        auto *hv2 = new (storage, syle::detail::placement_tag{}) syle::hv();
        assert(hv2->init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        const uint64_t epoch2 = hv2->backend_epoch();
        assert(epoch2 > epoch1);
        assert(hv2->shutdown_backend() == syle::hv_status::ok);
        hv2->~hv();
    }

    void test_concrete_backends_honest_unsupported() {
        // Verify concrete vmx::backend and svm::backend never fake success or synthesize HLT
        // for unwired ring-0 hardware operations.
        const auto host_vendor = syle::detect_host_vendor();

        syle::hv_caps vmx_caps{};
        const auto vmx_probe_st = syle::vmx::backend::probe(vmx_caps);
        assert(vmx_probe_st ==
               (host_vendor == syle::hv_vendor::intel_vmx ? syle::hv_status::ok : syle::hv_status::unsupported));

        uint64_t root_pa = 0;
        uint64_t root_token = 0;
        syle::host_ops empty_ops{};
        syle::hv_caps default_caps{};
        assert(syle::vmx::backend::enable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::vmx::backend::disable_pcpu(0u) == syle::hv_status::unsupported);
        // vmx::backend::mmu_* is wired to vmx::ept: missing host_ops or unknown roots return invalid_arg.
        assert(syle::vmx::backend::mmu_init(empty_ops, default_caps, 1u, root_pa, root_token) ==
               syle::hv_status::invalid_arg);
        assert(root_pa == 0u && root_token == 0u);
        assert(syle::vmx::backend::mmu_map(0x1000u, 0x0u, 0x10000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_arg);
        assert(syle::vmx::backend::mmu_flush(1u, 0x101eu) == syle::hv_status::invalid_arg);
        assert(syle::vmx::backend::mmu_destroy(0x1000u) == syle::hv_status::invalid_arg);

        syle::hv_caps svm_caps{};
        const auto svm_probe_st = syle::svm::backend::probe(svm_caps);
        assert(svm_probe_st ==
               (host_vendor == syle::hv_vendor::amd_svm ? syle::hv_status::ok : syle::hv_status::unsupported));
        assert(syle::svm::backend::enable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::disable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_init(empty_ops, default_caps, 1u, root_pa, root_token) ==
               syle::hv_status::unsupported);
        assert(root_pa == 0u && root_token == 0u);
        assert(syle::svm::backend::mmu_map(0x1000u, 0x0u, 0x10000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_flush(1u, 0x1000u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_destroy(0x1000u) == syle::hv_status::unsupported);

        syle::vmx::backend::cpu_state vmx_cpu{};
        assert(syle::vmx::backend::cpu_bind(vmx_cpu, 0u) == syle::hv_status::invalid_state);
        assert(syle::vmx::backend::cpu_init(vmx_cpu, 0u, 0x101eu) == syle::hv_status::ok);
        assert(syle::vmx::backend::cpu_bind(vmx_cpu, 0u) == syle::hv_status::unsupported);
        syle::hv_exit ex{};
        assert(syle::vmx::backend::cpu_run(vmx_cpu, ex) == syle::hv_status::not_bound);
        assert(syle::vmx::backend::cpu_destroy(vmx_cpu) == syle::hv_status::ok);

        syle::svm::backend::cpu_state svm_cpu{};
        assert(syle::svm::backend::cpu_bind(svm_cpu, 0u) == syle::hv_status::invalid_state);
        assert(syle::svm::backend::cpu_init(svm_cpu, 0u, 0x101eu) == syle::hv_status::invalid_arg);
        assert(syle::svm::backend::cpu_init(svm_cpu, 0u, 0x1000u) == syle::hv_status::ok);
        assert(syle::svm::backend::cpu_bind(svm_cpu, 0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::cpu_run(svm_cpu, ex) == syle::hv_status::not_bound);
        assert(syle::svm::backend::cpu_destroy(svm_cpu) == syle::hv_status::ok);
    }

    void test_hvmem_stage2_managed_mutual_exclusion() {
        syle::hv host_hv{};
        syle::host_ops ops{};
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);

        // Empty slat remains idempotent on both destroy() and release_managed().
        syle::test::memory_fixture empty_mem{};
        assert(empty_mem.destroy(host_hv) == syle::hv_status::ok);
        assert(empty_mem.release_managed(host_hv) == syle::hv_status::ok);

        // Typed Stage-2 slat must reject release_managed() without wiping root/owner/active_mems.
        g_mock = {};
        syle::test::memory_fixture typed_mem{};
        assert(typed_mem.init(host_hv, 7u) == syle::hv_status::ok);
        const uint64_t saved_pa = typed_mem.root_pa();
        const uint64_t saved_tok = typed_mem.root_token();
        assert(saved_pa != 0u && saved_tok != 0u && host_hv.active_mems() == 1u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::invalid_state);
        assert(typed_mem.valid() && typed_mem.bound_to(host_hv));
        assert(typed_mem.root_pa() == saved_pa && typed_mem.root_token() == saved_tok);
        assert(host_hv.active_mems() == 1u);

        // Quarantined typed slat must also reject release_managed() and remain retryable via destroy().
        g_mock.fail_mmu_destroys = 1u;
        assert(typed_mem.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(typed_mem.stage2_quarantined() && host_hv.active_mems() == 1u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::invalid_state);
        assert(typed_mem.stage2_quarantined() && typed_mem.root_pa() == saved_pa);
        assert(host_hv.active_mems() == 1u);

        assert(typed_mem.destroy(host_hv) == syle::hv_status::ok);
        assert(!typed_mem.valid() && !typed_mem.stage2_quarantined() && host_hv.active_mems() == 0u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::ok);

        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    struct test_ept_page_pool {
            static constexpr size_t kCap = 64;
            alignas(4096) uint8_t storage[kCap][4096]{};
            bool in_use[kCap]{};
            uint32_t alloc_count{};
            uint32_t free_count{};
            uint32_t invept_count{};
            uint16_t last_space_id{};
            uint64_t last_root_token{};
            bool fail_invept{};
            bool fail_alloc{};
            void (*on_invept)(void *) noexcept {};
            void *on_invept_ctx{};

            static uint64_t hpa_of(size_t idx) noexcept {
                return 0x100000ull + static_cast<uint64_t>(idx) * 4096ull;
            }

            static bool alloc_page(void *raw, uint64_t &out_hpa, void *&out_va) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                if (self.fail_alloc)
                    return false;
                for (size_t i = 0; i < kCap; ++i) {
                    if (!self.in_use[i]) {
                        self.in_use[i] = true;
                        std::memset(self.storage[i], 0xaa, 4096);  // Poison to prove backend zeroes pages
                        out_hpa = hpa_of(i);
                        out_va = self.storage[i];
                        ++self.alloc_count;
                        return true;
                    }
                }
                return false;
            }

            static void free_page(void *raw, uint64_t hpa, void *va) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                assert(hpa >= 0x100000ull && ((hpa - 0x100000ull) % 4096ull) == 0);
                const size_t idx = static_cast<size_t>((hpa - 0x100000ull) / 4096ull);
                assert(idx < kCap && self.in_use[idx] && va == self.storage[idx]);
                self.in_use[idx] = false;
                ++self.free_count;
            }

            static bool broadcast_invept(void *raw, uint16_t space_id, uint64_t root_token) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                ++self.invept_count;
                self.last_space_id = space_id;
                self.last_root_token = root_token;
                if (self.on_invept)
                    self.on_invept(self.on_invept_ctx);
                return !self.fail_invept;
            }

            static uint64_t *map_hpa(void *raw, uint64_t hpa) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                if (hpa < 0x100000ull || ((hpa - 0x100000ull) % 4096ull) != 0)
                    return nullptr;
                const size_t idx = static_cast<size_t>((hpa - 0x100000ull) / 4096ull);
                return (idx < kCap && self.in_use[idx]) ? reinterpret_cast<uint64_t *>(self.storage[idx]) : nullptr;
            }

            static bool owns_hpa(void *raw, uint64_t hpa) noexcept {
                return map_hpa(raw, hpa) != nullptr;
            }
    };

    /* Host-portable adapter that delegates ALL Stage-2 MMU calls directly to syle::vmx::backend
     * while allowing probe() to succeed even on non-Intel CI hosts. */
    struct vmx_stage2_test_backend : syle::vmx::backend {
            static syle::hv_status probe(syle::hv_caps &caps) noexcept {
                caps = {};
                caps.vendor = syle::hv_vendor::intel_vmx;
                caps.phys_addr_bits = 48u;
                caps.has_ept_npt = true;
                return syle::hv_status::ok;
            }
    };

    static_assert(syle::detail::hv_backend<vmx_stage2_test_backend>);

    void test_vmx_backend_stage2_ept_vertical() {
        test_ept_page_pool pool{};
        syle::host_ops ops{};
        ops.pages = {&pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.broadcast_invept = test_ept_page_pool::broadcast_invept;
        ops.smp.ctx = &pool;

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);

        // 1. Two independent Stage-2 spaces on the same hv instance.
        syle::test::memory_fixture mem1{};
        syle::test::memory_fixture mem2{};
        assert(mem1.init(host_hv, 11u) == syle::hv_status::ok);
        assert(mem2.init(host_hv, 22u) == syle::hv_status::ok);
        assert(host_hv.active_mems() == 2u);
        assert(mem1.valid() && mem2.valid());
        assert(mem1.root_pa() != 0 && mem2.root_pa() != 0 && mem1.root_pa() != mem2.root_pa());
        assert(mem1.root_token() == (mem1.root_pa() | 0x1eu));

        // 2. Map 4KB WB, 4KB UC MMIO, and 2MB large WB page into mem1.
        assert(mem1.map(0x1000u, 0x200000u, 0x1000u, {1, 1, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(mem1.map(0x2000u, 0xfee00000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::uc}) == syle::hv_status::ok);
        assert(mem1.map(0x200000u, 0x400000u, 0x200000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::ok);

        // Conflict & invalid perm checks (delegate directly to vmx::ept).
        assert(mem1.map(0x1000u, 0x300000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::busy);
        assert(mem1.map(0x3000u, 0x300000u, 0x1000u, {0, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_arg);

        // Walk actual 4-level EPT tables in pool via hv_ept_query to prove single underlying EPT format.
        hv_ept_view view{
            {&pool, nullptr, test_ept_page_pool::map_hpa, test_ept_page_pool::owns_hpa}, mem1.root_pa(), 48u, true};
        hv_ept_mapping m{};
        assert(hv_ept_query(&view, 0x1000u, &m) == HV_EPT_OK);
        assert(m.hpa == 0x200000u && m.page_shift == 12u && m.permissions == 7u && m.memory_type == 6u);
        assert(hv_ept_query(&view, 0x2000u, &m) == HV_EPT_OK);
        assert(m.hpa == 0xfee00000u && m.page_shift == 12u && m.permissions == 3u && m.memory_type == 0u);
        assert(hv_ept_query(&view, 0x200000u, &m) == HV_EPT_OK);
        assert(m.hpa == 0x400000u && m.page_shift == 21u && m.permissions == 3u && m.memory_type == 6u);

        // 3. Protect a 4KB sub-page inside the 2MB large mapping -> triggers vmx::ept 2MB->4KB split.
        assert(mem1.protect(0x201000u, 0x1000u, {1, 0, 1, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        assert(hv_ept_query(&view, 0x200000u, &m) == HV_EPT_OK);
        assert(m.hpa == 0x400000u && m.page_shift == 12u && m.permissions == 3u && m.memory_type == 6u);
        assert(hv_ept_query(&view, 0x201000u, &m) == HV_EPT_OK);
        assert(m.hpa == 0x401000u && m.page_shift == 12u && m.permissions == 5u && m.memory_type == 6u);

        // 4. Unmap & absent check.
        assert(mem1.unmap(0x1000u, 0x1000u) == syle::hv_status::ok);
        assert(hv_ept_query(&view, 0x1000u, &m) == HV_EPT_ABSENT);
        assert(mem1.unmap(0x1000u, 0x1000u) == syle::hv_status::invalid_arg);

        // 5. Flush invokes broadcast_invept with (space_id, root_token).
        const uint32_t inv_before = pool.invept_count;
        assert(mem1.flush() == syle::hv_status::ok);
        assert(pool.invept_count == inv_before + 1u);
        assert(pool.last_space_id == 11u && pool.last_root_token == mem1.root_token());

        // 6. Cross-comparison with direct vmx::ept on identical mapping sequence.
        test_ept_page_pool ref_pool{};
        syle::vmx::ept ref_ept{};
        const syle::vmx::ept_caps rcaps{48u, true, true, true, true};
        const hv_ept_pages rpages{
            &ref_pool,
            [](void *raw, unsigned, uint64_t) noexcept -> uint64_t {
                uint64_t hpa = 0;
                void *va = nullptr;
                if (!test_ept_page_pool::alloc_page(raw, hpa, va))
                    return 0;
                std::memset(va, 0, 4096);
                return hpa;
            },
            test_ept_page_pool::map_hpa,
            test_ept_page_pool::owns_hpa,
        };
        const syle::vmx::ept_control rctrl{
            &ref_pool,
            [](void *) noexcept {
                return true;
            },
            [](void *raw, uint64_t eptp) noexcept {
                return test_ept_page_pool::broadcast_invept(raw, 11u, eptp);
            },
            [](void *) noexcept {
                return true;
            },
            [](void *raw) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                for (size_t i = 0; i < test_ept_page_pool::kCap; ++i) {
                    if (self.in_use[i])
                        test_ept_page_pool::free_page(raw, test_ept_page_pool::hpa_of(i), self.storage[i]);
                }
                return true;
            },
        };
        assert(ref_ept.initialize(rcaps, rpages, rctrl));
        assert(ref_ept.map(0x200000u, 0x400000u, 0x200000u, 3u, 6u, true) == HV_EPT_OK);
        assert(ref_ept.protect(0x201000u, 0x1000u, 5u) == HV_EPT_OK);
        hv_ept_mapping rm{};
        assert(ref_ept.translate(0x201000u, rm) == HV_EPT_OK);
        assert(hv_ept_query(&view, 0x201000u, &m) == HV_EPT_OK);
        assert(rm.hpa == m.hpa && rm.page_shift == m.page_shift && rm.permissions == m.permissions &&
               rm.memory_type == m.memory_type);
        assert(ref_ept.close());
        assert(ref_pool.free_count == ref_pool.alloc_count);

        // 7. Teardown INVEPT failure -> quarantine -> retain pages & active_mems -> retry succeeds & frees all pages.
        // Also verify mem2 remains unaffected while mem1 is quarantined and destroyed.
        assert(mem2.map(0x1000u, 0x800000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        pool.fail_invept = true;
        assert(mem1.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(mem1.stage2_quarantined() && !mem1.valid() && !mem1.bound_to(host_hv));
        assert(host_hv.active_mems() == 2u);
        assert(pool.free_count == 0u);  // No table pages freed while INVEPT failed!
        assert(mem1.map(0x5000u, 0x500000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_state);
        assert(mem1.flush() == syle::hv_status::invalid_state);

        // Recover INVEPT and retry destroy on mem1; then destroy mem2 cleanly.
        pool.fail_invept = false;
        assert(mem1.destroy(host_hv) == syle::hv_status::ok);
        assert(!mem1.stage2_quarantined() && mem1.root_pa() == 0u && host_hv.active_mems() == 1u);
        assert(mem2.valid() && mem2.bound_to(host_hv));
        assert(mem2.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.active_mems() == 0u);
        assert(pool.free_count == pool.alloc_count && pool.alloc_count > 0u);

        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    struct test_vmx_pcpu_hw {
            static constexpr size_t kPages = 8;
            alignas(4096) uint8_t pages[kPages][4096]{};
            bool in_use[kPages]{};
            uint32_t alloc_count{};
            uint32_t free_count{};
            bool fail_release{};

            bool vmxon_active{};
            uint64_t vmxon_pa{};
            uint64_t current_vmcs{};
            uint32_t vmclear_calls{};
            uint32_t vmptrld_calls{};
            uint32_t invept_calls{};
            uint32_t vmxoff_calls{};
            uint32_t enter_calls{};

            bool fail_invept{};
            bool fail_enter{};
            bool fail_vmwrite{};
            uint32_t fail_vmwrite_field_once{};
            uint32_t fail_read_msr{};
            uint64_t cr0_fixed1_override{};
            bool use_cr0_fixed1_override{};
            bool fail_vmclear_on_active{};

            static constexpr size_t kMaxFields = 128;
            uint32_t field_ids[kMaxFields]{};
            uint64_t field_vals[kMaxFields]{};
            size_t field_count{};

            uint64_t next_exit_reason{48u};
            uint64_t next_exit_qual{0x183u};
            uint64_t next_exit_insn_len{3u};
            uint64_t next_exit_guest_linear{0xffff800000001000ull};
            uint64_t next_exit_guest_phys{0x1000ull};
            uint64_t next_guest_rip{0x2004ull};

            static uint64_t hpa_of(size_t idx) noexcept {
                return 0x20000000ull + static_cast<uint64_t>(idx) * 4096ull;
            }

            static uint64_t mem_alloc(void *ctx) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                for (size_t i = 0; i < kPages; ++i) {
                    if (!self.in_use[i]) {
                        self.in_use[i] = true;
                        ++self.alloc_count;
                        return hpa_of(i);
                    }
                }
                return 0;
            }

            static bool mem_release(void *ctx, uint64_t pa) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                if (self.fail_release)
                    return false;
                for (size_t i = 0; i < kPages; ++i) {
                    if (self.in_use[i] && hpa_of(i) == pa) {
                        self.in_use[i] = false;
                        ++self.free_count;
                        return true;
                    }
                }
                return false;
            }

            static void *mem_map(void *ctx, uint64_t pa) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                for (size_t i = 0; i < kPages; ++i) {
                    if (self.in_use[i] && hpa_of(i) == pa)
                        return self.pages[i];
                }
                return nullptr;
            }

            static bool mem_wb(void *, uint64_t) noexcept {
                return true;
            }

            static bool capture(void *ctx, vmx_host *h) noexcept {
                const auto *self = static_cast<const test_vmx_pcpu_hw *>(ctx);
                if (self && self->current_vmcs != 0u)
                    return false;
                *h = {};
                h->es = 0x10u;
                h->cs = 0x08u;
                h->ss = 0x10u;
                h->ds = 0x10u;
                h->fs = 0x10u;
                h->gs = 0x10u;
                h->tr = 0x28u;
                h->tr_access = 0x8bu;
                h->tr_limit = 103u;
                h->gdt_limit = 0x40u;
                h->idt_limit = 0xfffu;
                h->gdt_base = 0xffff800000010000ull;
                h->idt_base = 0xffff800000020000ull;
                h->tr_base = 0xffff800000030000ull;
                h->cr0 = 0x80050033ull;
                h->cr3 = 0x100000ull;
                h->cr4 = (1ull << 5) | (1ull << 9) | (1ull << 13);
                h->dr7 = 0x400ull;
                h->flags = 0x2ull;
                return true;
            }

            static bool read_msr(void *ctx, uint32_t msr, uint64_t *out) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                if (self.fail_read_msr == msr)
                    return false;
                switch (msr) {
                    case 0x3au:
                        *out = 5ull;
                        return true;
                    case 0x480u:
                        *out = 1ull | (6ull << 50) | (4096ull << 32);
                        return true;
                    case 0x481u:
                    case 0x482u:
                    case 0x483u:
                    case 0x484u:
                    case 0x485u:
                    case 0x48bu:
                    case 0x48cu:
                        *out = 0ull;
                        return true;
                    case 0x486u:
                        *out = 0x80000001ull;
                        return true;
                    case 0x487u:
                        *out = self.use_cr0_fixed1_override ? self.cr0_fixed1_override : 0xffffffffull;
                        return true;
                    case 0x488u:
                        *out = (1ull << 13);
                        return true;
                    case 0x489u:
                        *out = 0xffffffffull;
                        return true;
                    case 0x277u:
                        *out = 0x0007040600070406ull;
                        return true;
                    case 0xc0000080u:
                        *out = 0x500ull;
                        return true;
                    case 0xc0000100u:
                    case 0xc0000101u:
                    case 0x174u:
                    case 0x175u:
                    case 0x176u:
                    case 0x1d9u:
                        *out = 0ull;
                        return true;
                    default:
                        return false;
                }
            }

            static bool vmxon(void *ctx, uint64_t pa) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                if (self.vmxon_active)
                    return false;
                self.vmxon_active = true;
                self.vmxon_pa = pa;
                return true;
            }

            static bool vmclear(void *ctx, uint64_t pa) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                ++self.vmclear_calls;
                if (self.fail_vmclear_on_active && self.current_vmcs == pa)
                    return false;
                if (self.current_vmcs == pa)
                    self.current_vmcs = 0;
                return true;
            }

            static bool vmptrld(void *ctx, uint64_t pa) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                ++self.vmptrld_calls;
                self.current_vmcs = pa;
                return true;
            }

            static bool vmwrite(void *ctx, uint32_t field, uint64_t val) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                if (self.fail_vmwrite || self.fail_vmwrite_field_once == field) {
                    self.fail_vmwrite_field_once = 0u;
                    return false;
                }
                for (size_t i = 0; i < self.field_count; ++i) {
                    if (self.field_ids[i] == field) {
                        self.field_vals[i] = val;
                        return true;
                    }
                }
                if (self.field_count >= kMaxFields)
                    return false;
                self.field_ids[self.field_count] = field;
                self.field_vals[self.field_count] = val;
                ++self.field_count;
                return true;
            }

            bool lookup_field(uint32_t field, uint64_t &out) const noexcept {
                for (size_t i = 0; i < field_count; ++i) {
                    if (field_ids[i] == field) {
                        out = field_vals[i];
                        return true;
                    }
                }
                return false;
            }

            static bool vmread(void *ctx, uint32_t field, uint64_t *out) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                return self.lookup_field(field, *out);
            }

            static bool invept(void *ctx, uint64_t) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                ++self.invept_calls;
                return !self.fail_invept;
            }

            static bool vmxoff(void *ctx) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                if (!self.vmxon_active)
                    return false;
                ++self.vmxoff_calls;
                self.vmxon_active = false;
                self.vmxon_pa = 0;
                return true;
            }

            static bool enter(void *ctx) noexcept {
                auto &self = *static_cast<test_vmx_pcpu_hw *>(ctx);
                ++self.enter_calls;
                if (self.fail_enter || !self.vmxon_active || self.current_vmcs == 0)
                    return false;
                (void)vmwrite(ctx, 0x4402u, self.next_exit_reason);
                (void)vmwrite(ctx, 0x6400u, self.next_exit_qual);
                (void)vmwrite(ctx, 0x440cu, self.next_exit_insn_len);
                (void)vmwrite(ctx, 0x640au, self.next_exit_guest_linear);
                (void)vmwrite(ctx, 0x2400u, self.next_exit_guest_phys);
                (void)vmwrite(ctx, 0x681eu, self.next_guest_rip);
                return true;
            }
    };

    void test_vmx_backend_pcpu_and_vcpu_vertical() {
        test_ept_page_pool ept_pool{};
        test_vmx_pcpu_hw hw{};
        vmx_session session{};
        vmx_ops vmx_ops{};
        vmx_ops.context = &hw;
        session.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release, test_vmx_pcpu_hw::mem_map,
                          test_vmx_pcpu_hw::mem_wb};
        vmx_ops.physical_bits = 48u;
        vmx_ops.intel_vmx = true;
        vmx_ops.capture = test_vmx_pcpu_hw::capture;
        vmx_ops.read_msr = test_vmx_pcpu_hw::read_msr;
        vmx_ops.vmxon = test_vmx_pcpu_hw::vmxon;
        vmx_ops.vmclear = test_vmx_pcpu_hw::vmclear;
        vmx_ops.vmptrld = test_vmx_pcpu_hw::vmptrld;
        vmx_ops.vmwrite = test_vmx_pcpu_hw::vmwrite;
        vmx_ops.invept = test_vmx_pcpu_hw::invept;
        vmx_ops.vmxoff = test_vmx_pcpu_hw::vmxoff;
        session.ops = vmx_ops;

        syle::vmx::backend::pcpu_transport transport{
            &session, &hw, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter,
        };
        // Rollback of a rejected VMXON must retain a refused page, even though active is false.
        session.ops.vmxon = [](void *, uint64_t) { return false; };
        hw.fail_release = true;
        assert(syle::vmx::backend::open_pcpu(0u, transport) == syle::hv_status::hw_fault);
        assert(!session.cpu.active && session.cpu.page && !hw.vmxon_active);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::busy);
        assert(syle::vmx::backend::close_pcpu(0u) == syle::hv_status::hw_fault);
        hw.fail_release = false;
        assert(syle::vmx::backend::close_pcpu(0u) == syle::hv_status::ok);
        assert(!session.cpu.page);
        assert(syle::vmx::backend::open_pcpu(0u, transport) == syle::hv_status::hw_fault);
        assert(!session.cpu.page && hw.free_count == 2u);
        for (bool occupied : hw.in_use)
            assert(!occupied);
        assert(hw.alloc_count == hw.free_count);
        hw.alloc_count = hw.free_count = 0; // Account for the normal execution path independently.
        session.ops = vmx_ops;
        assert(syle::vmx::backend::register_pcpu(0u, transport) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(0u, transport) == syle::hv_status::busy);

        syle::host_ops ops{};
        ops.pages = {&ept_pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.broadcast_invept = test_ept_page_pool::broadcast_invept;
        ops.smp.ctx = &ept_pool;

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);

        // A failed explicit enable must distinguish a rejected request from a
        // real cleanup obligation. Only the allocating instance may retry it.
        syle::hv other{};
        assert(other.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        session.ops.vmxon = [](void *, uint64_t) { return false; };
        assert(other.enable_on_cpu(0u) == syle::hv_status::hw_fault);
        assert(!session.cpu.page && other.disable_on_cpu(0u) == syle::hv_status::invalid_state);
        hw.fail_release = true;
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::hw_fault);
        assert(session.cpu.page && !session.cpu.active);
        assert(host_hv.shutdown_backend() == syle::hv_status::busy);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::busy);
        assert(other.enable_on_cpu(0u) == syle::hv_status::busy);
        assert(other.disable_on_cpu(0u) == syle::hv_status::invalid_state);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::hw_fault);
        hw.fail_release = false;
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(!session.cpu.page && hw.alloc_count == hw.free_count);
        hw.alloc_count = hw.free_count = 0;
        session.ops = vmx_ops;

        // 1. Enable pCPU 0 via single vmx_session implementation.
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        assert(other.enable_on_cpu(0u) == syle::hv_status::busy);
        assert(other.disable_on_cpu(0u) == syle::hv_status::invalid_state);
        assert(other.shutdown_backend() == syle::hv_status::ok);
        assert(session.cpu.active && session.cpu.page != 0 && hw.vmxon_active);
        assert(host_hv.shutdown_backend() == syle::hv_status::busy && host_hv.is_ready());
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::busy);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::busy);

        // 2. Create real EPT + vCPU and bind to pCPU 0.
        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 3u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 7u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 0 && hw.current_vmcs != 0 && hw.vmptrld_calls == 1u);

        // Verify EPTP was written into the active VMCS.
        uint64_t vmcs_val = 0;
        assert(hw.lookup_field(0x201au, vmcs_val) && vmcs_val == mem.root_token());

        // Two-tier teardown enforcement: cannot disable pCPU while vCPU is bound.
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::busy);

        // 3. Live VMCS sync on regs/sregs/msr/event while bound.
        syle::hv_gprs regs{};
        regs.rip = 0x2000u;
        regs.rsp = 0x9000u;
        regs.rflags = 0x202u;
        assert(slot->set_regs(regs) == syle::hv_status::ok);
        assert(hw.lookup_field(0x681eu, vmcs_val) && vmcs_val == 0x2000u);
        assert(hw.lookup_field(0x681cu, vmcs_val) && vmcs_val == 0x9000u);

        syle::hv_sregs sregs{};
        sregs.cr0 = 0x80050033u;
        sregs.cr3 = 0x300000u;
        sregs.efer = 0xd01u;
        assert(slot->set_sregs(sregs) == syle::hv_status::ok);
        assert(hw.lookup_field(0x6802u, vmcs_val) && vmcs_val == 0x300000u);

        // Fixed-bit MSR failures and a valid all-zero fixed1 mask fail closed before VMCS writes.
        auto invalid_sregs = sregs;
        invalid_sregs.cr0 |= UINT64_C(1) << 5;
        hw.use_cr0_fixed1_override = true;
        hw.cr0_fixed1_override = 0u;
        assert(slot->set_sregs(invalid_sregs) == syle::hv_status::hw_fault);
        hw.use_cr0_fixed1_override = false;
        hw.fail_read_msr = 0x487u;
        assert(slot->set_sregs(sregs) == syle::hv_status::hw_fault);
        hw.fail_read_msr = 0u;

        // A failed entry-controls write after Guest EFER commits restores VMCS EFER
        // and leaves the software EFER cache unchanged.
        uint64_t old_entry_controls = 0u;
        uint64_t old_guest_efer = 0u;
        assert(hw.lookup_field(0x4012u, old_entry_controls));
        assert(hw.lookup_field(0x2806u, old_guest_efer));
        const uint64_t old_cached_efer = sregs.efer;
        hw.fail_vmwrite_field_once = 0x4012u;
        assert(slot->set_msr(0xc0000080u, 0x501u) == syle::hv_status::hw_fault);
        assert(hw.lookup_field(0x4012u, vmcs_val) && vmcs_val == old_entry_controls);
        assert(hw.lookup_field(0x2806u, vmcs_val) && vmcs_val == old_guest_efer);
        syle::hv_sregs after_efer_failure{};
        assert(slot->get_sregs(after_efer_failure) == syle::hv_status::ok);
        assert(after_efer_failure.efer == old_cached_efer);

        assert(slot->set_msr(0x277u, 0x0606060606060606ull) == syle::hv_status::ok);
        assert(hw.lookup_field(0x2804u, vmcs_val) && vmcs_val == 0x0606060606060606ull);

        syle::hv_event ev{syle::event_type::ext_irq, 0x40u, false, 0u, 0u};
        assert(slot->inject_event(ev) == syle::hv_status::ok);
        assert(hw.lookup_field(0x4016u, vmcs_val) && vmcs_val == ((UINT64_C(1) << 31) | 0x40u));

        // 4. Execute VM-entry and decode VM-exit + refreshed guest RIP.
        syle::hv_exit ex{};
        assert(slot->run(ex) == syle::hv_status::ok);
        assert(hw.enter_calls == 1u);
        assert(ex.reason == syle::exit_reason::ept_npt_violation);
        assert(ex.qual == 0x183u && ex.insn_len == 3u);
        assert(ex.guest_phys == 0x1000u && ex.guest_linear == 0xffff800000001000ull);
        syle::hv_gprs out_regs{};
        assert(slot->get_regs(out_regs) == syle::hv_status::ok);
        assert(out_regs.rip == 0x2004u);

        // Ordinary data exits through the production capture with scripted
        // VMCS transport. No actual memory operation or MMIO dispatch occurs.
        assert(test_vmx_pcpu_hw::vmwrite(&hw, 0x4408u, 0u));  // No vectoring in progress.
        using data_kind = syle::hv_translated_data_kind;
        const auto check_data = [&](uint64_t qual, data_kind expected) {
            hw.next_exit_qual = qual;
            assert(slot->run(ex) == syle::hv_status::ok);
            const auto observation = ex.translated_data();
            assert(observation.kind == expected);
            assert(observation.guest_linear == hw.next_exit_guest_linear);
            assert(observation.guest_phys == hw.next_exit_guest_phys);
            assert(ex.io.kind == syle::hv_io_kind::none && !slot->io_pending());
        };
        check_data(0x181u, data_kind::read);
        check_data(0x582u, data_kind::write);  // Includes ordinary linear-page read/write attribute.
        hw.next_exit_reason = 12u;             // A subsequent HLT must not retain the previous sample.
        assert(slot->run(ex) == syle::hv_status::ok);
        assert(ex.reason == syle::exit_reason::hlt && ex.translated_data().kind == data_kind::none);
        hw.next_exit_reason = 48u;
        hw.next_exit_qual = 0x183u;

        // 4b. EPT quiescent vs detached guards + mutual exclusion + EPT-root readiness gate:
        //     - While vCPU is bound to pCPU but idle, flush/edit MUST succeed.
        //     - While EPT is dirty (un-flushed or after failed INVEPT), VM entry MUST be rejected
        //       with invalid_state until flush() succeeds.
        //     - While an EPT edit/flush is in flight (kExecEditBit held), VM entry MUST be rejected
        //       with busy.
        //     - Stage-2 destroy MUST still fail while any vCPU is bound/attached.
        assert(mem.flush() == syle::hv_status::ok);
        assert(mem.map(0x4000u, 0x404000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        const uint32_t enters_before_dirty = hw.enter_calls;
        assert(slot->run(ex) == syle::hv_status::invalid_state);
        assert(hw.enter_calls == enters_before_dirty);

        // Failed INVEPT leaves EPT dirty -> run() must remain rejected; concurrent run() during flush returns busy.
        struct flush_probe_ctx {
                syle::test::cpu_fixture *slot{};
                bool checked{};
                syle::hv_status status{syle::hv_status::ok};
        } fprobe{&slot, false, syle::hv_status::ok};

        ept_pool.on_invept = [](void *raw) noexcept {
            auto &fp = *static_cast<flush_probe_ctx *>(raw);
            fp.checked = true;
            syle::hv_exit tmp{};
            fp.status = (*fp.slot)->run(tmp);
        };
        ept_pool.on_invept_ctx = &fprobe;
        ept_pool.fail_invept = true;
        assert(mem.flush() == syle::hv_status::hw_fault);
        assert(fprobe.checked && fprobe.status == syle::hv_status::busy);
        assert(slot->run(ex) == syle::hv_status::invalid_state);
        assert(hw.enter_calls == enters_before_dirty);

        // Retry flush succeeds -> EPT becomes ready again -> run() succeeds.
        ept_pool.fail_invept = false;
        fprobe.checked = false;
        fprobe.status = syle::hv_status::ok;
        assert(mem.flush() == syle::hv_status::ok);
        assert(fprobe.checked && fprobe.status == syle::hv_status::busy);
        ept_pool.on_invept = nullptr;
        ept_pool.on_invept_ctx = nullptr;
        assert(slot->run(ex) == syle::hv_status::ok);
        assert(hw.enter_calls == enters_before_dirty + 1u);
        assert(syle::vmx::backend::mmu_destroy(mem.root_pa()) == syle::hv_status::hw_fault);

        // 5. Unbind VMCLEAR failure (INVEPT decoupled from unbind per §7.2) -> quarantine -> retry VMCLEAR -> VMCS page
        // release failure retains page & root borrow -> retry succeeds.
        hw.fail_vmclear_on_active = true;
        const uint32_t vmclear_before_unbind = hw.vmclear_calls;
        const uint32_t invept_before_unbind = hw.invept_calls;
        assert(slot->unbind_pcpu() == syle::hv_status::hw_fault);
        assert(slot->quarantined());
        assert(hw.vmclear_calls == vmclear_before_unbind + 1u);
        assert(hw.invept_calls == invept_before_unbind);
        assert(slot->run(ex) == syle::hv_status::invalid_state);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::busy);

        hw.fail_vmclear_on_active = false;
        hw.fail_release = true;
        assert(slot.destroy(mem) == syle::hv_status::hw_fault);
        assert(slot.active() && slot->quarantined());
        assert(hw.vmclear_calls == vmclear_before_unbind + 2u);  // Retry executed VMCLEAR once!
        assert(hw.invept_calls == invept_before_unbind);         // Unbind/destroy never triggers mechanical INVEPT!
        assert(hw.free_count == 0u);                             // VMCS page retained for retry!
        assert(mem.destroy(host_hv) == syle::hv_status::busy);   // Root borrow retained!
        assert(syle::vmx::backend::mmu_destroy(mem.root_pa()) == syle::hv_status::hw_fault);  // Still attached!

        hw.fail_release = false;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active());
        assert(hw.vmclear_calls == vmclear_before_unbind + 2u);  // VMCLEAR not replayed after clear succeeded!

        // 6. Clean teardown: slat -> disable_on_cpu -> unregister_pcpu -> shutdown_backend.
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(!session.cpu.active && session.cpu.page == 0 && !hw.vmxon_active);
        assert(hw.free_count == hw.alloc_count && hw.alloc_count == 2u);  // VMXON + VMCS pages both freed!
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_vmx_backend_managed_stage2_space() {
        static_assert(syle::vmx::backend::kMaxPcpus == syle::kHvMaxPcpus && syle::vmx::backend::kMaxPcpus >= 128u,
                      "vmx::backend::kMaxPcpus must match unified 128-CPU SYLE_HMP_MAX_LANES contract");
        test_ept_page_pool pool{};
        syle::vmx::backend::stage2_space space{};
        assert(!space.active());
        assert(space.acquire() == syle::hv_status::ok);
        assert(space.active());
        // Re-acquiring an already active single-ownership handle must fail with busy.
        assert(space.acquire() == syle::hv_status::busy);

        // At most one borrowed hv_mmu view may be active at a time.
        syle::hv_mmu mmu{};
        syle::hv_mmu dup{};
        assert(space.borrow_mmu(mmu) == syle::hv_status::ok);
        assert(mmu.bound());
        assert(space.borrow_mmu(dup) == syle::hv_status::busy);
        assert(!dup.bound());
        assert(mmu.closed() && !space.can_edit());

        const syle::vmx::ept_caps caps{48u, true, true, true, true};
        const hv_ept_pages pages{
            &pool,
            [](void *raw, unsigned, uint64_t) noexcept -> uint64_t {
                uint64_t hpa = 0;
                void *va = nullptr;
                if (!test_ept_page_pool::alloc_page(raw, hpa, va))
                    return 0;
                std::memset(va, 0, 4096);
                return hpa;
            },
            test_ept_page_pool::map_hpa,
            test_ept_page_pool::owns_hpa,
        };
        const syle::vmx::ept_control ctrl{
            &pool,
            [](void *) noexcept {
                return true;
            },
            [](void *raw, uint64_t eptp) noexcept {
                return test_ept_page_pool::broadcast_invept(raw, 7u, eptp);
            },
            [](void *) noexcept {
                return true;
            },
            [](void *raw) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                for (size_t i = 0; i < test_ept_page_pool::kCap; ++i) {
                    if (self.in_use[i])
                        test_ept_page_pool::free_page(raw, test_ept_page_pool::hpa_of(i), self.storage[i]);
                }
                return true;
            },
        };

        // Missing any required ept_control callback must be rejected before mutating slot state.
        uint64_t bad_eptp = 0;
        syle::vmx::ept_control missing_q = ctrl;
        missing_q.quiescent = nullptr;
        assert(space.init(caps, pages, missing_q, bad_eptp) == syle::hv_status::invalid_arg);
        syle::vmx::ept_control missing_d = ctrl;
        missing_d.detached = nullptr;
        assert(space.init(caps, pages, missing_d, bad_eptp) == syle::hv_status::invalid_arg);
        syle::vmx::ept_control missing_r = ctrl;
        missing_r.release_tables = nullptr;
        assert(space.init(caps, pages, missing_r, bad_eptp) == syle::hv_status::invalid_arg);
        syle::vmx::ept_control not_quiescent = ctrl;
        not_quiescent.quiescent = [](void *) noexcept {
            return false;
        };
        assert(space.init(caps, pages, not_quiescent, bad_eptp) == syle::hv_status::hw_fault);
        assert(mmu.closed() && !space.can_edit());

        uint64_t eptp1 = 0;
        assert(space.init(caps, pages, ctrl, eptp1) == syle::hv_status::ok);
        assert(eptp1 != 0 && space.can_edit());
        assert(mmu.map(0x1000u, 0x200000u, 0x1000u, 3u, 6u, true) == syle::hv_mmu_rc::ok);
        assert(mmu.pub() && mmu.ready());

        // Rejected duplicate init() must NOT overwrite active external_ctrl callbacks.
        uint32_t poison_hits = 0;
        const syle::vmx::ept_control poison_ctrl{
            &poison_hits,
            [](void *raw) noexcept {
                ++*static_cast<uint32_t *>(raw);
                return false;
            },
            [](void *raw, uint64_t) noexcept {
                ++*static_cast<uint32_t *>(raw);
                return false;
            },
            [](void *raw) noexcept {
                ++*static_cast<uint32_t *>(raw);
                return false;
            },
            [](void *raw) noexcept {
                ++*static_cast<uint32_t *>(raw);
                return false;
            },
        };
        uint64_t dup_eptp = 0;
        assert(space.init(caps, pages, poison_ctrl, dup_eptp) == syle::hv_status::busy);
        assert(dup_eptp == 0 && poison_hits == 0u);

        syle::hv_mmu_map xlated{};
        assert(space.translate(0x1000u, xlated) == syle::hv_mmu_rc::ok);
        assert(xlated.hpa == 0x200000u);

        // External-backing managed spaces cannot be destroyed via mmu_destroy or released while still open.
        const uint64_t root_pa1 = eptp1 & ~UINT64_C(0xfff);
        assert(syle::vmx::backend::mmu_destroy(root_pa1) == syle::hv_status::invalid_state);
        assert(space.release() == syle::hv_status::busy);

        // Revoking must invalidate previously issued copies of hv_mmu, even across subsequent re-borrow.
        syle::hv_mmu stale_copy = mmu;
        assert(stale_copy.bound() && stale_copy.xlate(0x1000u, xlated) == syle::hv_mmu_rc::ok);
        space.revoke_mmu();
        assert(!mmu.bound() && !stale_copy.bound());
        assert(stale_copy.xlate(0x1000u, xlated) == syle::hv_mmu_rc::inval);
        assert(stale_copy.map(0x2000u, 0x201000u, 0x1000u, 3u, 6u, true) == syle::hv_mmu_rc::inval);
        assert(stale_copy.unmap(0x1000u, 0x1000u) == syle::hv_mmu_rc::inval);
        assert(stale_copy.prot(0x1000u, 0x1000u, 1u) == syle::hv_mmu_rc::inval);
        assert(stale_copy.retype(0x1000u, 0x1000u, 6u) == syle::hv_mmu_rc::inval);
        assert(!stale_copy.can_edit() && !stale_copy.sync() && !stale_copy.pub() && !stale_copy.try_close());
        assert(!stale_copy.ready() && stale_copy.failed() && stale_copy.closed() && stale_copy.root_pa() == 0u);

        syle::hv_mmu mmu2{};
        assert(space.borrow_mmu(mmu2) == syle::hv_status::ok);
        assert(mmu2.bound() && mmu2.xlate(0x1000u, xlated) == syle::hv_mmu_rc::ok);
        // Stale copy from generation 1 remains permanently invalid even while generation 2 is active.
        assert(!stale_copy.bound() && stale_copy.xlate(0x1000u, xlated) == syle::hv_mmu_rc::inval);
        assert(stale_copy.try_close() == false);

        // Closing uses original ctrl (never poison_ctrl), frees tables, and blocks release while view is borrowed.
        assert(mmu2.try_close() && mmu2.closed() && pool.free_count == pool.alloc_count && poison_hits == 0u);
        assert(syle::vmx::backend::mmu_destroy(root_pa1) == syle::hv_status::invalid_arg);
        assert(space.release() == syle::hv_status::busy);

        // Same owner handle can re-initialize for next generation, close, revoke borrowed view, and release.
        uint64_t eptp2 = 0;
        assert(space.init(caps, pages, ctrl, eptp2) == syle::hv_status::ok);
        assert(eptp2 != 0 && mmu2.pub() && space.close() == syle::hv_status::ok && mmu2.closed());
        assert(pool.free_count == pool.alloc_count);
        assert(space.release() == syle::hv_status::busy);
        space.revoke_mmu();
        assert(!mmu2.bound());
        assert(space.release() == syle::hv_status::ok);
        assert(!space.active());
    }

    void test_hvmem_managed_stage2_lifecycle() {
        struct pool_state {
                alignas(4096) uint8_t pages[16][4096]{};
                bool used[16]{};
                size_t alloc_count{};
                size_t free_count{};
                bool quiescent{true};
                bool detached{true};
                bool fail_invalidate{};
                size_t invalidate_count{};
                void (*on_invalidate)(void *) noexcept {};
                void *on_invalidate_ctx{};
        } pool{};

        const syle::stage2_table_ops table_ops{
            &pool,
            [](void *raw, unsigned, uint64_t) noexcept -> uint64_t {
                auto &p = *static_cast<pool_state *>(raw);
                for (size_t i = 0; i < 16; ++i) {
                    if (!p.used[i]) {
                        p.used[i] = true;
                        ++p.alloc_count;
                        return reinterpret_cast<uint64_t>(p.pages[i]);
                    }
                }
                return 0u;
            },
            [](void *raw, uint64_t pa) noexcept -> uint64_t * {
                auto &p = *static_cast<pool_state *>(raw);
                for (size_t i = 0; i < 16; ++i) {
                    if (p.used[i] && reinterpret_cast<uint64_t>(p.pages[i]) == pa)
                        return reinterpret_cast<uint64_t *>(p.pages[i]);
                }
                return nullptr;
            },
            [](void *raw, uint64_t pa) noexcept -> bool {
                auto &p = *static_cast<pool_state *>(raw);
                for (size_t i = 0; i < 16; ++i) {
                    if (p.used[i] && reinterpret_cast<uint64_t>(p.pages[i]) == pa)
                        return true;
                }
                return false;
            },
        };
        const syle::stage2_control_ops ctrl_ops{
            &pool,
            [](void *raw) noexcept -> bool {
                return static_cast<pool_state *>(raw)->quiescent;
            },
            [](void *raw, uint64_t) noexcept -> bool {
                auto &p = *static_cast<pool_state *>(raw);
                ++p.invalidate_count;
                if (p.on_invalidate)
                    p.on_invalidate(p.on_invalidate_ctx);
                return !p.fail_invalidate;
            },
            [](void *raw) noexcept -> bool {
                return static_cast<pool_state *>(raw)->detached;
            },
            [](void *raw) noexcept -> bool {
                auto &p = *static_cast<pool_state *>(raw);
                for (size_t i = 0; i < 16; ++i) {
                    if (p.used[i]) {
                        p.used[i] = false;
                        ++p.free_count;
                    }
                }
                return true;
            },
        };

        syle::hv host{};
        syle::hv other_host{};
        syle::host_ops ops{};
        assert(host.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        assert(other_host.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);

        syle::test::memory_fixture mem{};
        assert(!mem.managed_active() && mem.closed());
        assert(mem.acquire_managed(host) == syle::hv_status::ok);
        assert(mem.managed_active() && !mem.closed() && host.active_mems() == 1u);
        assert(mem.acquire_managed(host) == syle::hv_status::invalid_state);

        syle::hv_mmu mmu{};
        assert(mem.borrow_mmu(mmu) == syle::hv_status::ok && mmu.bound());
        syle::hv_mmu dup{};
        assert(mem.borrow_mmu(dup) == syle::hv_status::busy && !dup.bound());

        uint64_t eptp = 0;
        assert(mem.init_managed(48u, table_ops, ctrl_ops, eptp) == syle::hv_status::ok);
        assert(eptp != 0 && mem.root_token() == eptp && mem.valid() && mem.bound_to(host));
        assert(!mem.bound_to(other_host));
        assert(mem.can_edit());
        assert(mmu.map(0x2000u, 0x202000u, 0x1000u, 3u, 6u, true) == syle::hv_mmu_rc::ok);
        syle::hv_mmu_map xlated{};
        assert(mem.translate(0x2000u, xlated) == syle::hv_mmu_rc::ok && xlated.hpa == 0x202000u);
        assert(mmu.pub() && mmu.ready());

        // Managed Stage-2 quiescent vs detached regression: bind a vCPU to pCPU 0 while idle ->
        // can_edit() and mmu.sync() MUST still succeed (matching firmware_machine.cpp:536),
        // while mmu.try_close() / close_managed() MUST remain rejected until unbind/destroy.
        {
            test_vmx_pcpu_hw mhw{};
            vmx_session msess{};
            vmx_ops mops{};
            mops.context = &mhw;
            msess.memory = {&mhw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                            test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            mops.physical_bits = 48u;
            mops.intel_vmx = true;
            mops.capture = test_vmx_pcpu_hw::capture;
            mops.read_msr = test_vmx_pcpu_hw::read_msr;
            mops.vmxon = test_vmx_pcpu_hw::vmxon;
            mops.vmclear = test_vmx_pcpu_hw::vmclear;
            mops.vmptrld = test_vmx_pcpu_hw::vmptrld;
            mops.vmwrite = test_vmx_pcpu_hw::vmwrite;
            mops.invept = test_vmx_pcpu_hw::invept;
            mops.vmxoff = test_vmx_pcpu_hw::vmxoff;
            msess.ops = mops;
            bool checked_during_run = false;
            bool edit_during_run = true;
            bool sync_during_run = true;
            syle::hv_mmu_rc map_during_run = syle::hv_mmu_rc::ok;

            struct run_probe_ctx {
                    syle::test::memory_fixture *mem{};
                    syle::hv_mmu *mmu{};
                    bool *checked{};
                    bool *edit_ok{};
                    bool *sync_ok{};
                    syle::hv_mmu_rc *map_rc{};
            } probe{&mem, &mmu, &checked_during_run, &edit_during_run, &sync_during_run, &map_during_run};

            static run_probe_ctx *g_probe = nullptr;
            g_probe = &probe;
            syle::vmx::backend::pcpu_transport mt{
                &msess,
                &mhw,
                test_vmx_pcpu_hw::vmread,
                [](void *raw) noexcept -> bool {
                    auto *p = g_probe;
                    if (p && p->mem && p->mmu) {
                        *p->checked = true;
                        *p->edit_ok = p->mem->can_edit();
                        *p->sync_ok = p->mmu->sync();
                        *p->map_rc = p->mmu->map(0x6000u, 0x206000u, 0x1000u, 3u, 6u, true);
                    }
                    return test_vmx_pcpu_hw::enter(raw);
                },
            };
            assert(syle::vmx::backend::register_pcpu(0u, mt) == syle::hv_status::ok);
            assert(host.enable_on_cpu(0u) == syle::hv_status::ok);
            syle::test::cpu_fixture mcpu{};
            assert(mcpu.make(host, 0u, mem) == syle::hv_status::ok);
            assert(mcpu->bind_pcpu(0u) == syle::hv_status::ok);
            // Bound & idle: quiescent must pass, detached/close must reject.
            assert(mem.can_edit());
            assert(mmu.sync());
            assert(!mmu.try_close());
            assert(mem.close_managed() == syle::hv_status::busy);

            // Dirty managed EPT + failed sync must reject VM entry with invalid_state;
            // concurrent VM entry during active sync must reject with busy.
            syle::hv_exit mex{};
            assert(mmu.map(0x4000u, 0x204000u, 0x1000u, 3u, 6u, true) == syle::hv_mmu_rc::ok);
            assert(!mmu.ready());
            assert(mcpu->run(mex) == syle::hv_status::invalid_state);

            struct managed_sync_probe {
                    syle::test::cpu_fixture *cpu{};
                    bool checked{};
                    syle::hv_status status{syle::hv_status::ok};
            } sprobe{&mcpu, false, syle::hv_status::ok};

            pool.on_invalidate = [](void *raw) noexcept {
                auto &sp = *static_cast<managed_sync_probe *>(raw);
                sp.checked = true;
                syle::hv_exit tmp{};
                sp.status = (*sp.cpu)->run(tmp);
            };
            pool.on_invalidate_ctx = &sprobe;
            pool.fail_invalidate = true;
            assert(!mmu.sync());
            assert(sprobe.checked && sprobe.status == syle::hv_status::busy);
            assert(!mmu.ready());
            assert(mcpu->run(mex) == syle::hv_status::invalid_state);
            pool.fail_invalidate = false;
            sprobe.checked = false;
            sprobe.status = syle::hv_status::ok;
            assert(mmu.sync() && mmu.ready());
            assert(sprobe.checked && sprobe.status == syle::hv_status::busy);
            pool.on_invalidate = nullptr;
            pool.on_invalidate_ctx = nullptr;

            // Actively running inside VM entry: exec_state > 0 must reject can_edit(), sync(), and map().
            assert(mcpu->run(mex) == syle::hv_status::ok);
            assert(checked_during_run && !edit_during_run && !sync_during_run &&
                   map_during_run == syle::hv_mmu_rc::inval);
            // Back to bound & idle after VM exit: quiescent passes again.
            assert(mem.can_edit() && mmu.sync());
            assert(mcpu->unbind_pcpu() == syle::hv_status::ok);
            assert(mcpu.destroy(mem) == syle::hv_status::ok);
            assert(host.disable_on_cpu(0u) == syle::hv_status::ok);
            assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
            g_probe = nullptr;
        }

        // Standard destroy() rejects managed slat; wrong host rejects release_managed(); unclosed/borrowed returns
        // busy.
        assert(mem.destroy(host) == syle::hv_status::invalid_state);
        assert(mem.release_managed(other_host) == syle::hv_status::invalid_arg);
        assert(mem.release_managed(host) == syle::hv_status::busy);

        // Closing via the borrowed hv_mmu view must immediately clear live root_pa/root_token/valid/bound_to.
        assert(mmu.try_close() && mmu.closed());
        assert(!mem.valid() && !mem.bound_to(host) && mem.root_pa() == 0u && mem.root_token() == 0u);
        assert(mem.close_managed() == syle::hv_status::ok);
        assert(pool.free_count == pool.alloc_count);
        assert(mem.release_managed(host) == syle::hv_status::busy);
        mem.revoke_mmu();
        assert(!mmu.bound());
        assert(mem.release_managed(host) == syle::hv_status::ok);
        assert(!mem.managed_active() && mem.closed() && host.active_mems() == 0u);

        // Verify managed Stage-2 vCPU admission vs ownership across both close entry points:
        // (1) Pre-publish initial BSP create_vp must still be admitted;
        // (2) Failed close via close_managed() OR borrowed mmu.try_close() retains root/ownership
        //     for retry while immediately rejecting new create_vp / cpu_init admission.
        bool fail_release_tables = false;

        struct retry_ctx {
                pool_state *pool;
                bool *fail_release;
        } rctx{&pool, &fail_release_tables};

        const syle::stage2_control_ops gated_ctrl_ops{
            &rctx,
            [](void *raw) noexcept -> bool {
                return static_cast<retry_ctx *>(raw)->pool->quiescent;
            },
            [](void *raw, uint64_t) noexcept -> bool {
                ++static_cast<retry_ctx *>(raw)->pool->invalidate_count;
                return true;
            },
            [](void *raw) noexcept -> bool {
                return static_cast<retry_ctx *>(raw)->pool->detached;
            },
            [](void *raw) noexcept -> bool {
                auto *c = static_cast<retry_ctx *>(raw);
                if (*c->fail_release)
                    return false;
                for (size_t i = 0; i < 16; ++i) {
                    if (c->pool->used[i]) {
                        std::memset(c->pool->pages[i], 0, 4096);
                        c->pool->used[i] = false;
                        ++c->pool->free_count;
                    }
                }
                return true;
            },
        };

        std::memset(pool.pages, 0, sizeof(pool.pages));
        assert(mem.acquire_managed(host) == syle::hv_status::ok);
        assert(mem.borrow_mmu(mmu) == syle::hv_status::ok && mmu.bound());
        uint64_t eptp2 = 0;
        assert(mem.init_managed(48u, table_ops, gated_ctrl_ops, eptp2) == syle::hv_status::ok);
        assert(eptp2 != 0 && !mmu.ready() && mem.bound_to(host) && mem.accepts_vcpu());

        // Pre-publish initial BSP binding must succeed, then destroy cleanly.
        syle::test::cpu_fixture bsp_slot{};
        assert(bsp_slot.make(host, 0u, mem) == syle::hv_status::ok);
        assert(mem.active_vcpus() == 1u);
        assert(bsp_slot.destroy(mem) == syle::hv_status::ok);
        assert(mem.active_vcpus() == 0u);

        // Path A: close_managed() enters closing and fails release_tables -> root/owner retained, new vCPU rejected.
        fail_release_tables = true;
        assert(mem.close_managed() == syle::hv_status::hw_fault);
        assert(mem.root_token() == eptp2 && mem.bound_to(host) && !mem.accepts_vcpu());
        assert(bsp_slot.make(host, 0u, mem) == syle::hv_status::invalid_state);
        assert(!bsp_slot.active() && mem.active_vcpus() == 0u);
        syle::vmx::backend::cpu_state direct_cpu{};
        assert(syle::vmx::backend::cpu_init(direct_cpu, 0u, eptp2) == syle::hv_status::invalid_state);
        // Retry succeeds cleanly once release_tables recovers.
        fail_release_tables = false;
        assert(mem.close_managed() == syle::hv_status::ok);
        assert(mem.root_token() == 0u && !mem.bound_to(host) && !mem.accepts_vcpu());

        // Path B: borrowed mmu.try_close() enters closing and fails release_tables -> shared backend state rejects
        // create_vp.
        uint64_t eptp3 = 0;
        assert(mem.init_managed(48u, table_ops, gated_ctrl_ops, eptp3) == syle::hv_status::ok);
        assert(eptp3 != 0 && mem.bound_to(host) && mem.accepts_vcpu());
        fail_release_tables = true;
        assert(!mmu.try_close());
        assert(mem.root_token() == eptp3 && mem.bound_to(host) && !mem.accepts_vcpu());
        assert(bsp_slot.make(host, 0u, mem) == syle::hv_status::invalid_state);
        assert(!bsp_slot.active() && mem.active_vcpus() == 0u);
        fail_release_tables = false;
        assert(mmu.try_close() && mmu.closed());
        assert(mem.root_token() == 0u && !mem.bound_to(host) && !mem.accepts_vcpu());
        assert(mem.close_managed() == syle::hv_status::ok);
        mem.revoke_mmu();
        assert(mem.release_managed(host) == syle::hv_status::ok);
        assert(host.active_mems() == 0u);

        assert(host.shutdown_backend() == syle::hv_status::ok);
        assert(other_host.shutdown_backend() == syle::hv_status::ok);
    }

    void test_phase_a_cross_cpu_handoff_and_unconfirmed_quarantine() {
        test_ept_page_pool ept_pool{};
        test_vmx_pcpu_hw hw0{};
        test_vmx_pcpu_hw hw1{};
        vmx_session sess0{};
        vmx_session sess1{};
        vmx_ops vmx_ops0{};
        vmx_ops vmx_ops1{};

        auto init_ops = [](test_vmx_pcpu_hw &hw, vmx_session &session, vmx_ops &ops) {
            ops.context = &hw;
            session.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            ops.physical_bits = 48u;
            ops.intel_vmx = true;
            ops.capture = test_vmx_pcpu_hw::capture;
            ops.read_msr = test_vmx_pcpu_hw::read_msr;
            ops.vmxon = test_vmx_pcpu_hw::vmxon;
            ops.vmclear = test_vmx_pcpu_hw::vmclear;
            ops.vmptrld = test_vmx_pcpu_hw::vmptrld;
            ops.vmwrite = test_vmx_pcpu_hw::vmwrite;
            ops.invept = test_vmx_pcpu_hw::invept;
            ops.vmxoff = test_vmx_pcpu_hw::vmxoff;
            session.ops = ops;
        };
        init_ops(hw0, sess0, vmx_ops0);
        init_ops(hw1, sess1, vmx_ops1);

        struct smp_sim {
                test_ept_page_pool *ept_pool{};
                uint32_t current{0};
                bool return_offline_on_1{false};
                bool timeout_on_0{false};
                bool cleared_on_1{false};
                bool retired{false};
                uint64_t last_unconfirmed_token{0};
                uint32_t calls_on_0{0};
                uint32_t calls_on_1{0};
        } sim{&ept_pool};

        syle::vmx::backend::pcpu_transport tr0{
            &sess0, &hw0, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter, syle::kHvXstateCapXcr0,
        };
        syle::vmx::backend::pcpu_transport tr1{
            &sess1, &hw1, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter, syle::kHvXstateCapXcr0,
        };
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(1u, tr1) == syle::hv_status::ok);

        syle::host_ops ops{};
        ops.pages = {&ept_pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.ctx = &sim;
        ops.smp.current_pcpu = [](void *c) noexcept -> uint32_t {
            return static_cast<smp_sim *>(c)->current;
        };
        ops.smp.pcpu_count = [](void *) noexcept -> uint32_t {
            return 2u;
        };
        ops.smp.broadcast_invept = [](void *c, uint16_t id, uint64_t tok) noexcept -> bool {
            return test_ept_page_pool::broadcast_invept(static_cast<smp_sim *>(c)->ept_pool, id, tok);
        };
        ops.smp.call_on_pcpu = [](void *c, uint32_t target, bool (*fn)(void *) noexcept, void *fn_ctx,
                                  uint64_t token) noexcept -> syle::smp_call_status {
            auto &s = *static_cast<smp_sim *>(c);
            if (syle::detail::domain_core_test_access::is_vmclear(fn, fn_ctx, target) && target == 1u)
                s.cleared_on_1 = true;
            if (target == 1u && s.return_offline_on_1)
                return syle::smp_call_status::offline;
            if (target == 0u && s.timeout_on_0) {
                s.last_unconfirmed_token = token;
                s.retired = false;
                return syle::smp_call_status::timed_out_unconfirmed;
            }
            if (target == 0u)
                ++s.calls_on_0;
            else if (target == 1u)
                ++s.calls_on_1;
            const uint32_t saved = s.current;
            s.current = target;
            const bool ok = fn(fn_ctx);
            s.current = saved;
            return ok ? syle::smp_call_status::ok : syle::smp_call_status::failed;
        };
        ops.smp.is_call_retired = [](void *c, uint32_t target, uint64_t token) noexcept -> bool {
            auto &s = *static_cast<smp_sim *>(c);
            return target == 0u && token == s.last_unconfirmed_token && s.retired;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(1u) == syle::hv_status::ok);

        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 9u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 0u, mem) == syle::hv_status::ok);

        // 1. Definitely-not-executed (offline) on initial bind -> rejects WITHOUT quarantine.
        sim.return_offline_on_1 = true;
        assert(slot->bind_pcpu(1u) == syle::hv_status::invalid_state);
        assert(!slot->quarantined() && slot->bound_pcpu() == -1 && sim.calls_on_1 == 0u);
        sim.return_offline_on_1 = false;

        // 2. Initial bind on pCPU 0 (same-CPU direct path, single VMCS page allocated on hw0).
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 0 && hw0.alloc_count == 2u && (hw1.alloc_count - hw1.free_count) == 1u);

        // 3. Confirmed cross-CPU migration 0 -> 1: unbind on pCPU 0 (no INVEPT), then bind on pCPU 1 via call_on_pcpu.
        const uint32_t invept0_before = hw0.invept_calls;
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 1 && sim.calls_on_1 == 1u);
        assert(hw0.invept_calls == invept0_before);
        // Single VMCS page ownership preserved (allocated once on hw0, never duplicated on hw1).
        assert(hw0.alloc_count == 2u && (hw1.alloc_count - hw1.free_count) == 1u);

        // 4. Migrate back 1 -> 0 via call_on_pcpu (current=1 so 0 is remote).
        sim.current = 1u;
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 0 && sim.calls_on_1 == 1u && sim.calls_on_0 == 1u);

        // Repeat from pCPU 0 so VMCLEAR on 1 must carry a nonzero target in its resident args.
        sim.current = 0u;
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 0 && sim.calls_on_1 == 3u && sim.calls_on_0 == 1u && sim.cleared_on_1);
        sim.current = 1u;

        // 5. Unconfirmed timeout during migration 0 -> 1 -> quarantine -> retain VMCS until is_call_retired!
        sim.timeout_on_0 = true;
        assert(slot->bind_pcpu(1u) == syle::hv_status::hw_fault);
        assert(slot->quarantined());
        assert(slot->bound_pcpu() == 0);  // Never published on pCPU 1!
        syle::hv_exit ex{};
        assert(slot->run(ex) == syle::hv_status::invalid_state);
        assert(slot->bind_pcpu(1u) == syle::hv_status::invalid_state);

        // While unconfirmed callback is NOT retired, destroy_cpu must refuse to vmclear or free VMCS page!
        assert(slot.destroy(mem) == syle::hv_status::hw_fault);
        assert(slot.active() && hw0.free_count == 0u);

        // Once old callback is confirmed retired and timeout cleared, destroy_cpu completes vmclear & frees VMCS page!
        sim.retired = true;
        sim.timeout_on_0 = false;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active());
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(1u) == syle::hv_status::ok);
        assert(hw0.free_count == hw0.alloc_count && hw0.alloc_count == 2u);
        assert(hw1.free_count == hw1.alloc_count && hw1.alloc_count == 2u);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(1u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);

        // 6. Verify host_ops.pages.try_free_page fail-retryable VMCS ownership + initial-bind timed_out_unconfirmed.
        struct try_pool {
                alignas(4096) uint8_t page[4096]{};
                uint32_t allocs{};
                uint32_t frees{};
                bool fail_free{false};
        } tpool{};

        hw0 = {};
        sess0 = {};
        sess0.memory = {&hw0, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                        test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
        sess0.ops = vmx_ops0;
        sim = {};
        sim.ept_pool = &ept_pool;
        sim.current = 1u;  // Make pCPU 0 remote so initial bind goes through call_on_pcpu.
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);

        syle::host_ops tops{};
        tops.pages.ctx = &tpool;
        tops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &tp_ref = *static_cast<try_pool *>(c);
            hpa = 0x200000ull + static_cast<uint64_t>(tp_ref.allocs) * 4096ull;
            va = tp_ref.page;
            ++tp_ref.allocs;
            return true;
        };
        tops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<try_pool *>(c)->frees;
        };
        tops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            auto &tp_ref = *static_cast<try_pool *>(c);
            if (tp_ref.fail_free)
                return false;
            ++tp_ref.frees;
            return true;
        };
        tops.smp = ops.smp;
        tops.smp.ctx = &sim;

        assert(host_hv.init_backend<vmx_stage2_test_backend>(tops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        // Temporarily switch to ept_pool-less single-level check: use direct cpu_init without EPT slot or mem.init:
        // tpool handles all allocations (EPT root + tables + VMCS).
        syle::test::memory_fixture tmem{};
        assert(tmem.init(host_hv, 10u) == syle::hv_status::ok);
        syle::test::cpu_fixture tslot{};
        assert(tslot.make(host_hv, 0u, tmem) == syle::hv_status::ok);

        sim.timeout_on_0 = true;
        assert(tslot->bind_pcpu(0u) == syle::hv_status::hw_fault);
        assert(tslot->quarantined() && tslot->bound_pcpu() == -1);
        assert(tslot.destroy(tmem) == syle::hv_status::hw_fault);

        sim.retired = true;
        sim.timeout_on_0 = false;
        tpool.fail_free = true;
        assert(tslot.destroy(tmem) == syle::hv_status::hw_fault);
        assert(tslot.active() && tslot->quarantined());

        tpool.fail_free = false;
        assert(tslot.destroy(tmem) == syle::hv_status::ok);
        assert(!tslot.active());
        // Verify legacy EPT slot_release_tables partial refusal compacts freed pages and retries cleanly.
        tpool.fail_free = true;
        assert(tmem.destroy(host_hv) == syle::hv_status::hw_fault);
        tpool.fail_free = false;
        assert(tmem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(tpool.frees == tpool.allocs && tpool.allocs == 2u);  // EPT root + VMCS both freed via try_free_page!
        assert(hw0.alloc_count == 1u && hw0.free_count == 1u);      // hw0 only held VMXON page!
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_phase_b_xstate_msr_swap_nested_and_run_guards() {
        test_vmx_pcpu_hw hw0{};
        test_vmx_pcpu_hw hw1{};
        vmx_session sess0{};
        vmx_session sess1{};
        vmx_ops ops0{};
        vmx_ops ops1{};

        auto init_ops = [](test_vmx_pcpu_hw &hw, vmx_session &session, vmx_ops &ops) {
            ops.context = &hw;
            session.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            ops.physical_bits = 48u;
            ops.intel_vmx = true;
            ops.capture = test_vmx_pcpu_hw::capture;
            ops.read_msr = test_vmx_pcpu_hw::read_msr;
            ops.vmxon = test_vmx_pcpu_hw::vmxon;
            ops.vmclear = test_vmx_pcpu_hw::vmclear;
            ops.vmptrld = test_vmx_pcpu_hw::vmptrld;
            ops.vmwrite = test_vmx_pcpu_hw::vmwrite;
            ops.invept = test_vmx_pcpu_hw::invept;
            ops.vmxoff = test_vmx_pcpu_hw::vmxoff;
            session.ops = ops;
        };
        init_ops(hw0, sess0, ops0);
        init_ops(hw1, sess1, ops1);

        auto field_val = [](const test_vmx_pcpu_hw &hw, uint32_t field) -> uint64_t {
            for (size_t k = 0; k < hw.field_count; ++k) {
                if (hw.field_ids[k] == field)
                    return hw.field_vals[k];
            }
            return UINT64_MAX;
        };

        struct run_guard_ctx {
                test_vmx_pcpu_hw *hw{};
                syle::vp *active_cpu{};
                uint32_t enter_count{};
                bool verify_running_guards{};
        };

        run_guard_ctx rctx0{&hw0, nullptr, 0u, false};
        run_guard_ctx rctx1{&hw1, nullptr, 0u, false};

        auto guarded_enter = [](void *raw) noexcept -> bool {
            auto &rc = *static_cast<run_guard_ctx *>(raw);
            ++rc.enter_count;
            if (rc.verify_running_guards && rc.active_cpu) {
                syle::hv_xstate tmp_xs{};
                assert(rc.active_cpu->get_xstate(tmp_xs) == syle::hv_status::busy);
                tmp_xs.supported_mask = syle::kHvXstateCapXcr0;
                tmp_xs.xcr0 = 3u;
                assert(rc.active_cpu->set_xstate(tmp_xs) == syle::hv_status::busy);
                syle::hv_msr_swap_entry ent{0xc0000081u, 0u, 0x1234u};
                assert(rc.active_cpu->set_msr_swap_list(&ent, 1u, nullptr, 0u) == syle::hv_status::busy);
                assert(rc.active_cpu->bind_pcpu(1u) == syle::hv_status::busy);
                assert(rc.active_cpu->unbind_pcpu() == syle::hv_status::busy);
                assert(rc.active_cpu->enter_nested_l2(0x400000u, 0x500000u, false, 0u) == syle::hv_status::busy);
                assert(rc.active_cpu->drain_nested_l2() == syle::hv_status::busy);
                syle::hv_exit nested_ex{};
                assert(rc.active_cpu->run(nested_ex) == syle::hv_status::busy);
            }
            return test_vmx_pcpu_hw::enter(rc.hw);
        };
        auto guarded_vmread = [](void *raw, uint32_t field, uint64_t *out) noexcept -> bool {
            return test_vmx_pcpu_hw::vmread(static_cast<run_guard_ctx *>(raw)->hw, field, out);
        };

        // Heterogeneous pCPU capabilities: pCPU 0 supports XCR0|FXSAVE|XSS; pCPU 1 supports only XCR0|FXSAVE.
        syle::vmx::backend::pcpu_transport tr0{
            &sess0, &rctx0,
            guarded_vmread, guarded_enter, syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave | syle::kHvXstateCapXss};
        syle::vmx::backend::pcpu_transport tr1{
            &sess1, &rctx1, guarded_vmread, guarded_enter, syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave};
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(1u, tr1) == syle::hv_status::ok);

        struct page_pool {
                alignas(4096) uint8_t pages[16][4096]{};
                uint32_t allocs{};
                uint32_t frees{};
                bool fail_free{false};
                bool invalid_pa_next{false};
                bool null_va_next{false};
                uint64_t last_pa{};
                void *last_va{};
        } pool{};

        syle::host_ops hops{};
        hops.pages.ctx = &pool;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.allocs >= 16u)
                return false;
            hpa = 0x400000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs];
            if (pp.invalid_pa_next) {
                hpa += 1u;
                pp.invalid_pa_next = false;
            }
            if (pp.null_va_next) {
                va = nullptr;
                pp.null_va_next = false;
            }
            pp.last_pa = hpa;
            pp.last_va = va;
            ++pp.allocs;
            return true;
        };
        hops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<page_pool *>(c)->frees;
        };
        hops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.fail_free)
                return false;
            ++pp.frees;
            return true;
        };

        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept {
            return true;
        };
        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(1u) == syle::hv_status::ok);

        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 20u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 0u, mem) == syle::hv_status::ok);

        // 1. hv_xstate: layout version, architectural FXSAVE reset, validation & unsupported checks.
        syle::hv_xstate xs{};
        assert(slot->get_xstate(xs) == syle::hv_status::ok);
        assert(xs.layout_version == syle::kHvXstateLayoutV1 && xs.reserved == 0u);
        assert(xs.xcr0 == 1u && xs.xss == 0u);
        assert(xs.fxsave[0] == 0x7fu && xs.fxsave[1] == 0x03u && xs.fxsave[24] == 0x80u && xs.fxsave[25] == 0x1fu);

        auto bad_ver = xs;
        bad_ver.layout_version = 99u;
        assert(slot->set_xstate(bad_ver) == syle::hv_status::invalid_arg);

        auto bad_xcr0 = xs;
        bad_xcr0.supported_mask = syle::kHvXstateCapXcr0;
        bad_xcr0.xcr0 = 0u;  // Bit 0 (x87) is architecturally required.
        assert(slot->set_xstate(bad_xcr0) == syle::hv_status::invalid_arg);

        auto bad_cap = xs;
        bad_cap.supported_mask = syle::kHvXstateCapXcr0 | (1ull << 60);
        assert(slot->set_xstate(bad_cap) == syle::hv_status::unsupported);

        auto bad_xss_no_cap = xs;
        bad_xss_no_cap.supported_mask = syle::kHvXstateCapXcr0;
        bad_xss_no_cap.xss = 0x100u;
        assert(slot->set_xstate(bad_xss_no_cap) == syle::hv_status::unsupported);

        // Bind to pCPU 0 (which supports XSS) and enable XSS + custom FXSAVE bytes.
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        syle::hv_xstate xs_full{};
        xs_full.layout_version = syle::kHvXstateLayoutV1;
        xs_full.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave | syle::kHvXstateCapXss;
        xs_full.xcr0 = 0x7u;
        xs_full.xss = 0x100u;
        for (size_t idx = 0; idx < syle::kHvXstateFxsaveBytes; ++idx)
            xs_full.fxsave[idx] = static_cast<uint8_t>((idx * 7u + 3u) & 0xffu);
        assert(slot->set_xstate(xs_full) == syle::hv_status::ok);

        // Attempt to migrate to incompatible pCPU 1 (no XSS): must reject WITHOUT unbinding or quarantining!
        assert(slot->bind_pcpu(1u) == syle::hv_status::unsupported);
        assert(slot->bound_pcpu() == 0 && !slot->quarantined());

        // Drop XSS requirement -> migration to pCPU 1 succeeds and preserves FXSAVE + XCR0 roundtrip!
        xs_full.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave;
        xs_full.xss = 0u;
        assert(slot->set_xstate(xs_full) == syle::hv_status::ok);
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok);
        assert(slot->bound_pcpu() == 1);
        syle::hv_xstate xs_rb{};
        assert(slot->get_xstate(xs_rb) == syle::hv_status::ok);
        assert(xs_rb.xcr0 == 0x7u && xs_rb.xss == 0u);
        for (size_t idx = 0; idx < syle::kHvXstateFxsaveBytes; ++idx)
            assert(xs_rb.fxsave[idx] == static_cast<uint8_t>((idx * 7u + 3u) & 0xffu));
        // On pCPU 1 (no XSS), setting XSS must explicitly fail with unsupported.
        auto want_xss = xs_rb;
        want_xss.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapXss;
        want_xss.xss = 0x200u;
        assert(slot->set_xstate(want_xss) == syle::hv_status::unsupported);

        // 2. All 6 lvs_msr_ids MSRs + PAT + APIC_BASE roundtrip.
        const uint32_t msrs[] = {0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u,
                                 0xc0000102u, 0xc0000103u, 0x00000277u, 0x0000001bu};
        for (size_t idx = 0; idx < sizeof(msrs) / sizeof(msrs[0]); ++idx) {
            const uint64_t val = 0x10000000ull + idx * 0x1111ull;
            assert(slot->set_msr(msrs[idx], val) == syle::hv_status::ok);
            uint64_t got = 0;
            assert(slot->get_msr(msrs[idx], got) == syle::hv_status::ok && got == val);
        }

        // 3. Backend-owned MSR swap list: validation, deep-copy isolation, VMCS sync & migration.
        assert(slot->set_msr_swap_list(nullptr, 1u, nullptr, 0u) == syle::hv_status::invalid_arg);
        syle::hv_msr_swap_entry bad_res{0xc0000081u, 1u, 0x55u};
        assert(slot->set_msr_swap_list(&bad_res, 1u, nullptr, 0u) == syle::hv_status::invalid_arg);
        syle::hv_msr_swap_entry oversized[syle::kHvMaxMsrSwapEntries + 1u]{};
        assert(slot->set_msr_swap_list(oversized, syle::kHvMaxMsrSwapEntries + 1u, nullptr, 0u) ==
               syle::hv_status::invalid_arg);

        {
            syle::hv_msr_swap_entry entry_tmp[2] = {
                {0xc0000081u, 0u, 0xaa00112233445566ull},
                {0xc0000082u, 0u, 0xbb00112233445566ull},
            };
            syle::hv_msr_swap_entry exit_tmp[1] = {
                {0xc0000102u, 0u, 0xcc00112233445566ull},
            };
            assert(slot->set_msr_swap_list(entry_tmp, 2u, exit_tmp, 1u) == syle::hv_status::ok);
            // Immediately poison caller's temporary stack buffers to prove backend owns its own storage!
            entry_tmp[0] = {0u, 0u, 0u};
            entry_tmp[1] = {0u, 0u, 0u};
            exit_tmp[0] = {0u, 0u, 0u};
        }
        // Verify VMCS fields on pCPU 1 and backend-owned hardware page contents.
        assert(field_val(hw1, 0x4014u) == 2u);
        assert(field_val(hw1, 0x400eu) == 1u);
        const uint64_t msr_pa = field_val(hw1, 0x200au);
        assert(msr_pa != 0u && field_val(hw1, 0x2006u) == msr_pa + 2048u);
        auto *hw_entry = static_cast<const syle::hv_msr_swap_entry *>(pool.last_va);
        assert(hw_entry[0].index == 0xc0000081u && hw_entry[0].value == 0xaa00112233445566ull);
        assert(hw_entry[1].index == 0xc0000082u && hw_entry[1].value == 0xbb00112233445566ull);
        auto *hw_exit =
            reinterpret_cast<const syle::hv_msr_swap_entry *>(static_cast<const uint8_t *>(pool.last_va) + 2048u);
        assert(hw_exit[0].index == 0xc0000102u && hw_exit[0].value == 0xcc00112233445566ull);

        // Migrate back to pCPU 0: VMCS MSR swap fields must re-sync on pCPU 0 without re-allocating page.
        const uint32_t allocs_before_mig = pool.allocs;
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(pool.allocs == allocs_before_mig);
        assert(field_val(hw0, 0x200au) == msr_pa && field_val(hw0, 0x4014u) == 2u);
        assert(field_val(hw0, 0x2006u) == msr_pa + 2048u && field_val(hw0, 0x400eu) == 1u);

        // 4. Non-running concurrency rules during active vp::run(hv_exit&).
        rctx0.active_cpu = &slot.cpu();
        rctx0.verify_running_guards = true;
        hw0.next_exit_reason = 10u;  // CPUID
        syle::hv_exit ex{};
        assert(slot->run(ex) == syle::hv_status::ok);
        assert(rctx0.enter_count == 1u && ex.reason == syle::exit_reason::cpuid && ex.raw_reason == 10u);
        rctx0.verify_running_guards = false;

        // 5. Nested VMCS boundary: separate L1 logical GPA, HW shadowing PA, L0 L2 exec VMCS PA;
        // drain-before-migrate/destroy.
        const uint64_t l1_exec_vmcs_pa = hw0.current_vmcs;
        assert(slot->enter_nested_l2(0x700000u, l1_exec_vmcs_pa, false, 0u) == syle::hv_status::invalid_arg);
        assert(slot->enter_nested_l2(0x700000u, 0x800123u, false, 0u) == syle::hv_status::invalid_arg);
        assert(slot->enter_nested_l2(0x700000u, 0x800000u, true, 0x800000u) == syle::hv_status::invalid_arg);
        assert(slot->enter_nested_l2(0x700000u, 0x800000u, true, 0x900000u) == syle::hv_status::ok);
        assert(slot->nested_l2_active());

        // While L2 is active, migrate/unbind/destroy must reject with busy WITHOUT quarantining!
        assert(slot->bind_pcpu(1u) == syle::hv_status::busy && !slot->quarantined() && slot->bound_pcpu() == 0);
        assert(slot->unbind_pcpu() == syle::hv_status::busy && !slot->quarantined() && slot->bound_pcpu() == 0);
        assert(slot.destroy(mem) == syle::hv_status::busy && !slot->quarantined() && slot.active());

        // drain_nested_l2() drains L2 -> migration and teardown succeed cleanly.
        assert(slot->drain_nested_l2() == syle::hv_status::ok);
        assert(!slot->nested_l2_active());
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok && slot->bound_pcpu() == 1);

        // 6. Fail-retryable cleanup of backend-owned MSR swap page + VMCS page on destroy_cpu.
        pool.fail_free = true;
        assert(slot.destroy(mem) == syle::hv_status::hw_fault);
        assert(slot.active() && slot->quarantined());
        pool.fail_free = false;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active());

        // Invalid MSR swap page results are rejected after cleanup and remain retryable.
        const syle::hv_msr_swap_entry invalid_page_entry{0xc0000102u, 0u, 0x1111ull};
        assert(slot.make(host_hv, 2u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        pool.invalid_pa_next = true;
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::hw_fault);
        assert(!slot->quarantined() && !sess0.quarantined);
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::ok);
        assert(slot.destroy(mem) == syle::hv_status::ok);

        assert(slot.make(host_hv, 3u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok);
        pool.null_va_next = true;
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::hw_fault);
        assert(!slot->quarantined() && !sess1.quarantined);
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::ok);
        assert(slot.destroy(mem) == syle::hv_status::ok);

        // Failed cleanup retains the invalid page and quarantines the session until destroy retries it.
        assert(slot.make(host_hv, 4u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        pool.invalid_pa_next = true;
        pool.fail_free = true;
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::hw_fault);
        assert(slot->quarantined() && sess0.quarantined);
        assert(slot->set_msr_swap_list(&invalid_page_entry, 1u, nullptr, 0u) == syle::hv_status::invalid_state);
        pool.fail_free = false;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active());
        assert(!sess0.quarantined);

        // Reusing the same vCPU slot on another pCPU must not retain a stale bitmap owner.
        syle::hv_cpu_controls msr_controls{};
        msr_controls.intercept_msr = true;
        assert(slot.make(host_hv, 5u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(slot->set_controls(msr_controls) == syle::hv_status::ok);
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(slot.make(host_hv, 6u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok);
        assert(slot->set_controls(msr_controls) == syle::hv_status::ok);
        assert(slot.destroy(mem) == syle::hv_status::ok);

        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(1u) == syle::hv_status::ok);
        assert(pool.frees == pool.allocs);  // All EPT, VMCS, MSR swap, and bitmap pages are reclaimed.
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(1u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_phase_a_borrowed_vmcs_single_ownership_and_unconfirmed_state() {
        test_vmx_pcpu_hw hw0{};
        test_vmx_pcpu_hw hw1{};
        vmx_session sess0{};
        vmx_session sess1{};
        vmx_ops ops0{};
        vmx_ops ops1{};
        auto init_ops = [](test_vmx_pcpu_hw &hw, vmx_session &session, vmx_ops &ops) {
            ops.context = &hw;
            session.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            ops.physical_bits = 48u;
            ops.intel_vmx = true;
            ops.capture = test_vmx_pcpu_hw::capture;
            ops.read_msr = test_vmx_pcpu_hw::read_msr;
            ops.vmxon = test_vmx_pcpu_hw::vmxon;
            ops.vmclear = test_vmx_pcpu_hw::vmclear;
            ops.vmptrld = test_vmx_pcpu_hw::vmptrld;
            ops.vmwrite = test_vmx_pcpu_hw::vmwrite;
            ops.invept = test_vmx_pcpu_hw::invept;
            ops.vmxoff = test_vmx_pcpu_hw::vmxoff;
            session.ops = ops;
        };
        init_ops(hw0, sess0, ops0);
        init_ops(hw1, sess1, ops1);

        syle::vmx::backend::pcpu_transport tr0{&sess0, &hw0, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter};
        syle::vmx::backend::pcpu_transport tr1{&sess1, &hw1, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter};
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(1u, tr1) == syle::hv_status::ok);

        struct handoff_smp_state {
                uint32_t current{0u};
                bool timeout_next{false};
                uint64_t pending_token{0u};
                uint64_t retired_token{0u};
        } smp{};

        struct page_pool {
                alignas(4096) uint8_t pages[16][4096]{};
                uint32_t allocs{};
                uint32_t frees{};
        } pool{};

        syle::host_ops hops{};
        hops.pages.ctx = &pool;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.allocs >= 16u)
                return false;
            hpa = 0x700000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs];
            ++pp.allocs;
            return true;
        };
        hops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<page_pool *>(c)->frees;
        };
        hops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            ++static_cast<page_pool *>(c)->frees;
            return true;
        };
        hops.smp.ctx = &smp;
        hops.smp.current_pcpu = [](void *c) noexcept -> uint32_t {
            return static_cast<const handoff_smp_state *>(c)->current;
        };
        hops.smp.pcpu_count = [](void *) noexcept -> uint32_t {
            return 2u;
        };
        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool {
            return true;
        };
        hops.smp.call_on_pcpu = [](void *c, uint32_t, bool (*fn)(void *) noexcept, void *fn_ctx,
                                   uint64_t token) noexcept -> syle::smp_call_status {
            auto &st = *static_cast<handoff_smp_state *>(c);
            if (st.timeout_next) {
                st.timeout_next = false;
                st.pending_token = token;
                return syle::smp_call_status::timed_out_unconfirmed;
            }
            const bool ok = fn(fn_ctx);
            st.retired_token = token;
            return ok ? syle::smp_call_status::ok : syle::smp_call_status::failed;
        };
        hops.smp.is_call_retired = [](void *c, uint32_t, uint64_t token) noexcept -> bool {
            const auto &st = *static_cast<const handoff_smp_state *>(c);
            return token != 0u && st.retired_token == token;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(1u) == syle::hv_status::ok);

        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 91u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 0u, mem) == syle::hv_status::ok);

        // 1. Single-ownership VMCS borrowing via vmx_session::rebind_borrowed:
        //    refresh_host() succeeds while pCPU is idle (matching native lvb_capture_idle),
        //    then bind_pcpu() loads owned_vmcs (so capture() would now reject),
        //    and rebind_borrowed() succeeds with zero duplicate allocation/VMCLEAR/VMPTRLD.
        assert(syle::vmx::session::refresh_guest_host(sess0));
        assert(sess0.open_stage == 3u);
        assert(slot->bind_pcpu(0u) == syle::hv_status::ok);
        assert(!syle::vmx::session::refresh_guest_host(sess0));
        const uint64_t owned_vmcs = slot->vmcs_pa();
        assert(owned_vmcs != 0u && syle::vmx::backend::owns_vmcs_page(owned_vmcs));
        assert(syle::vmx::backend::owns_vmcs_page(owned_vmcs));

        const uint32_t hw0_allocs_before = hw0.alloc_count;
        const uint32_t hw0_frees_before = hw0.free_count;
        const uint32_t hw0_vmclears_before = hw0.vmclear_calls;
        const uint32_t hw0_vmptrlds_before = hw0.vmptrld_calls;
        const uint32_t pool_allocs_before = pool.allocs;
        const uint32_t pool_frees_before = pool.frees;

        const syle::vmx::vmx_guest_binding gb{
            &mem,
            mem.root_token(),
            [](const void *, uint64_t) -> bool {
                return false;
            },
            [](const void *, const lvp_caps *, lvp_plan *plan) -> bool {
                plan->count = 1u;
                plan->fields[0] = {0x681eu, 0x1000u};
                return true;
            },
        };
        assert(syle::vmx::session::rebind_guest_borrowed(sess0, gb, 0xffff800000001000ull, 0xffff800000002000ull,
                                                     owned_vmcs));
        assert(sess0.vmcs.page == owned_vmcs && sess0.vmcs.borrowed && sess0.ready && sess0.open_stage == 10u);
        assert(hw0.alloc_count == hw0_allocs_before && pool.allocs == pool_allocs_before);
        assert(hw0.vmclear_calls == hw0_vmclears_before && hw0.vmptrld_calls == hw0_vmptrlds_before);

        // release_vmcs() on borrowed VMCS detaches without releasing the single owner's page.
        assert(syle::vmx::session::release_session_vmcs(sess0));
        assert(sess0.vmcs.page == 0u && !sess0.vmcs.borrowed && sess0.vmcs.detached);
        assert(hw0.free_count == hw0_frees_before && pool.frees == pool_frees_before);
        assert(syle::vmx::backend::owns_vmcs_page(owned_vmcs));

        // Destroying vp releases the single VMCS page exactly once.
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active() && !syle::vmx::backend::owns_vmcs_page(owned_vmcs));
        assert(pool.frees == pool_frees_before + 1u);

        // 2. Unconfirmed remote MSR-swap update quarantines until retirement is observed.
        assert(slot.make(host_hv, 1u, mem) == syle::hv_status::ok);
        assert(slot->bind_pcpu(1u) == syle::hv_status::ok && slot->bound_pcpu() == 1);
        const syle::hv_msr_swap_entry entry{0xc0000102u, 0u, 0xfeedfaceull};
        smp.timeout_next = true;
        assert(slot->set_msr_swap_list(&entry, 1u, nullptr, 0u) == syle::hv_status::hw_fault);
        assert(sess1.quarantined && slot->quarantined() && smp.pending_token != 0u);
        assert(slot->set_msr_swap_list(&entry, 1u, nullptr, 0u) == syle::hv_status::invalid_state);
        smp.retired_token = smp.pending_token;
        smp.pending_token = 0u;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active() && !sess1.quarantined);

        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(1u) == syle::hv_status::ok);
        assert(pool.frees == pool.allocs);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(1u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_r3_ap_vmcs_switch_and_native_xstate_run() {
        test_vmx_pcpu_hw hw0{};
        vmx_session sess0{};

        struct switch_state {
                test_vmx_pcpu_hw *hw{};
                uint64_t current_vmcs{};
                uint32_t switch_calls{};
                bool fail_vmwrite{};
                bool fail_switch{};
        } sw{&hw0, 0u, 0u, false, false};

        vmx_ops ops0{};
        ops0.context = &sw;
        sess0.memory = {&hw0, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release, test_vmx_pcpu_hw::mem_map,
                        test_vmx_pcpu_hw::mem_wb};
        ops0.physical_bits = 48u;
        ops0.intel_vmx = true;
        ops0.capture = [](void *ctx, vmx_host *h) -> bool {
            return test_vmx_pcpu_hw::capture(static_cast<switch_state *>(ctx)->hw, h);
        };
        ops0.read_msr = [](void *ctx, uint32_t m, uint64_t *v) -> bool {
            return test_vmx_pcpu_hw::read_msr(static_cast<switch_state *>(ctx)->hw, m, v);
        };
        ops0.vmxon = [](void *ctx, uint64_t pa) -> bool {
            return test_vmx_pcpu_hw::vmxon(static_cast<switch_state *>(ctx)->hw, pa);
        };
        ops0.vmclear = [](void *ctx, uint64_t pa) -> bool {
            auto *s = static_cast<switch_state *>(ctx);
            if (!test_vmx_pcpu_hw::vmclear(s->hw, pa))
                return false;
            if (s->current_vmcs == pa)
                s->current_vmcs = 0u;
            return true;
        };
        // Enforce vmx_native.cpp::load invariant: reject vmptrld when another VMCS is already current.
        ops0.vmptrld = [](void *ctx, uint64_t pa) -> bool {
            auto *s = static_cast<switch_state *>(ctx);
            if (s->current_vmcs != 0u && s->current_vmcs != pa)
                return false;
            if (!test_vmx_pcpu_hw::vmptrld(s->hw, pa))
                return false;
            s->current_vmcs = pa;
            return true;
        };
        ops0.vmwrite = [](void *ctx, uint32_t f, uint64_t v) -> bool {
            auto *s = static_cast<switch_state *>(ctx);
            if (s->fail_vmwrite)
                return false;
            return test_vmx_pcpu_hw::vmwrite(s->hw, f, v);
        };
        ops0.invept = [](void *ctx, uint64_t e) -> bool {
            return test_vmx_pcpu_hw::invept(static_cast<switch_state *>(ctx)->hw, e);
        };
        ops0.vmxoff = [](void *ctx) -> bool {
            return test_vmx_pcpu_hw::vmxoff(static_cast<switch_state *>(ctx)->hw);
        };

        struct native_xstate_harness {
                switch_state *sw{};
                uint64_t host_xcr0{1u};
                uint64_t host_xstate_bv{1u};
                uint8_t host_fx_tag{0xA5u};
                uint64_t hw_xcr0{1u};
                uint64_t hw_xstate_bv{1u};
                uint8_t hw_fx_tag{0xA5u};
                uint64_t hw_lstar{0xFFFF800000001000ull};
                uint64_t host_lstar{0xFFFF800000001000ull};
                uint32_t save_calls{};
                uint32_t load_guest_calls{};
                uint32_t load_host_calls{};
                uint32_t enter_native_calls{};
                bool fail_enter{};
                bool fail_host_restore{};
        } xh{&sw};

        syle::vmx::backend::pcpu_transport tr0{};
        tr0.session = &sess0;
        sess0.ops = ops0;
        tr0.run_ctx = &xh;
        tr0.vmread = [](void *, uint32_t field, uint64_t *out) noexcept -> bool {
            if (field == 0x4402u)
                *out = 10u;
            else if (field == 0x681eu)
                *out = 0x2000u;
            else
                *out = 0u;
            return true;
        };
        tr0.enter = nullptr;
        tr0.enter_native = [](void *ctx) noexcept -> bool {
            auto *h = static_cast<native_xstate_harness *>(ctx);
            ++h->enter_native_calls;
            assert(h->hw_xcr0 == 3u && h->hw_fx_tag == 0x5Au);
            if (h->fail_enter)
                return false;
            h->hw_fx_tag = 0x7Cu;
            return true;
        };
        tr0.current_vmcs = [](void *ctx) noexcept -> uint64_t {
            return static_cast<native_xstate_harness *>(ctx)->sw->current_vmcs;
        };
        tr0.switch_vmcs = [](void *ctx, uint64_t from_pa, uint64_t to_pa) noexcept -> bool {
            auto *s = static_cast<native_xstate_harness *>(ctx)->sw;
            if (s->fail_switch || s->current_vmcs != from_pa || from_pa == to_pa)
                return false;
            ++s->switch_calls;
            s->current_vmcs = to_pa;
            return true;
        };
        tr0.xstate_save = nullptr;
        tr0.xstate_load = nullptr;
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);

        struct page_pool {
                alignas(4096) uint8_t pages[16][4096]{};
                uint32_t allocs{};
                uint32_t frees{};
        } pool{};

        syle::host_ops hops{};
        hops.pages.ctx = &pool;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.allocs >= 16u)
                return false;
            hpa = 0x800000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs];
            ++pp.allocs;
            return true;
        };
        hops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<page_pool *>(c)->frees;
        };
        hops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            ++static_cast<page_pool *>(c)->frees;
            return true;
        };
        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool {
            return true;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);

        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 92u) == syle::hv_status::ok);

        // 1. Bind BSP vCPU (vcpu 0) on pCPU 0 -> current_vmcs becomes bsp_pa.
        syle::test::cpu_fixture bsp{};
        assert(bsp.make(host_hv, 0u, mem) == syle::hv_status::ok);
        assert(bsp->bind_pcpu(0u) == syle::hv_status::ok);
        const uint64_t bsp_pa = bsp->vmcs_pa();
        assert(bsp_pa != 0u && sw.current_vmcs == bsp_pa && sw.switch_calls == 0u);

        // 2. Bind AP vCPU (vcpu 1) on the SAME pCPU 0 while bsp_pa is current:
        //    must transition via switch_vmcs instead of failing in vmptrld!
        syle::test::cpu_fixture ap{};
        assert(ap.make(host_hv, 1u, mem) == syle::hv_status::ok);
        assert(ap->bind_pcpu(0u) == syle::hv_status::ok);
        const uint64_t ap_pa = ap->vmcs_pa();
        assert(ap_pa != 0u && ap_pa != bsp_pa && sw.current_vmcs == ap_pa && sw.switch_calls == 1u);

        // 3. Rollback check: if sync_full_vmcs fails during a switch transition,
        //    current_vmcs must be restored to prev_pa cleanly.
        syle::test::cpu_fixture ap2{};
        assert(ap2.make(host_hv, 2u, mem) == syle::hv_status::ok);
        sw.fail_vmwrite = true;
        assert(ap2->bind_pcpu(0u) == syle::hv_status::hw_fault);
        assert(sw.current_vmcs == ap_pa);
        sw.fail_vmwrite = false;
        assert(ap2.destroy(mem) == syle::hv_status::ok);

        // 4. Native run without xstate hooks must return unsupported.
        bsp->on_native_bound(static_cast<void *>(&xh));
        syle::hv_exit ex{};
        assert(bsp->run(ex) == syle::hv_status::unsupported);
        assert(xh.enter_native_calls == 0u);

        // Re-register pCPU 0 with xstate_save + xstate_load hooks.
        assert(ap.destroy(mem) == syle::hv_status::ok);
        assert(bsp.destroy(mem) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);

        tr0.xstate_save = [](void *ctx, syle::hv_xstate *out) noexcept -> bool {
            auto *h = static_cast<native_xstate_harness *>(ctx);
            ++h->save_calls;
            out->xcr0 = h->hw_xcr0;
            out->xstate_bv = h->hw_xstate_bv;
            out->fxsave[0] = h->hw_fx_tag;
            return true;
        };
        tr0.xstate_load = [](void *ctx, const syle::hv_xstate *in, bool is_guest) noexcept -> bool {
            auto *h = static_cast<native_xstate_harness *>(ctx);
            if (is_guest) {
                ++h->load_guest_calls;
                h->hw_xcr0 = in->xcr0;
                h->hw_xstate_bv = in->xstate_bv;
                h->hw_fx_tag = in->fxsave[0];
                return true;
            }
            ++h->load_host_calls;
            if (h->fail_host_restore)
                return false;
            h->hw_xcr0 = h->host_xcr0;
            h->hw_xstate_bv = in->xstate_bv;
            h->hw_fx_tag = in->fxsave[0];
            return true;
        };
        tr0.read_msr = [](void *ctx, uint32_t msr, uint64_t *out) noexcept -> bool {
            auto *h = static_cast<native_xstate_harness *>(ctx);
            *out = (msr == 0xc0000082u) ? h->hw_lstar : 0u;
            return true;
        };
        tr0.write_msr = [](void *ctx, uint32_t msr, uint64_t val) noexcept -> bool {
            auto *h = static_cast<native_xstate_harness *>(ctx);
            if (msr == 0xc0000082u)
                h->hw_lstar = val;
            return true;
        };
        assert(syle::vmx::backend::register_pcpu(0u, tr0) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);

        // Keep BOTH bsp and ap bound to pCPU 0 simultaneously during run().
        assert(bsp.make(host_hv, 0u, mem) == syle::hv_status::ok);
        assert(bsp->bind_pcpu(0u) == syle::hv_status::ok);
        bsp->on_native_bound(static_cast<void *>(&xh));
        const uint64_t bsp_pa2 = bsp->vmcs_pa();

        assert(ap.make(host_hv, 1u, mem) == syle::hv_status::ok);
        assert(ap->bind_pcpu(0u) == syle::hv_status::ok);
        ap->on_native_bound(static_cast<void *>(&xh));
        const uint64_t ap_pa2 = ap->vmcs_pa();
        assert(sw.current_vmcs == ap_pa2);

        syle::hv_xstate xs{};
        xs.layout_version = syle::kHvXstateLayoutV1;
        xs.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave;
        xs.xcr0 = 3u;
        xs.xstate_bv = 2u;
        xs.fxsave[0] = 0x5Au;
        assert(bsp->set_xstate(xs) == syle::hv_status::ok);
        assert(bsp->set_msr(0xc0000082u, 0xFFFF900000002000ull) == syle::hv_status::ok);
        assert(ap->set_xstate(xs) == syle::hv_status::ok);

        // Invalid xstate_bv must be rejected up front by set_xstate.
        syle::hv_xstate bad_xs = xs;
        bad_xs.xstate_bv = 4u;
        assert(bsp->set_xstate(bad_xs) == syle::hv_status::invalid_arg);

        // Single authoritative state check: unified vp get_xstate/set_xstate + get_msr must reflect
        // cpu.xstate (including xstate_bv) + msr directly without legacy backend_*_extended adapters.
        assert(bsp->has_typed_backend());
        syle::hv_xstate chk{};
        uint64_t lstar_chk = 0;
        assert(bsp->get_xstate(chk) == syle::hv_status::ok && chk.fxsave[0] == 0x5Au && chk.xstate_bv == 2u);
        assert(bsp->get_msr(0xc0000082u, lstar_chk) == syle::hv_status::ok && lstar_chk == 0xFFFF900000002000ull);
        chk.xstate_bv = 1u;
        chk.fxsave[0] = 0x5Bu;
        assert(bsp->set_xstate(chk) == syle::hv_status::ok);
        syle::hv_xstate chk2{};
        assert(bsp->get_xstate(chk2) == syle::hv_status::ok && chk2.fxsave[0] == 0x5Bu && chk2.xstate_bv == 1u);
        chk.fxsave[0] = 0x5Au;
        chk.xstate_bv = 2u;
        assert(bsp->set_xstate(chk) == syle::hv_status::ok);

        // Running bsp while ap_pa2 is current on pCPU 0 must switch VMCS to bsp_pa2 first!
        const uint32_t switches_before_bsp = sw.switch_calls;
        assert(bsp->run(ex) == syle::hv_status::ok);
        assert(sw.current_vmcs == bsp_pa2 && sw.switch_calls == switches_before_bsp + 1u);
        assert(xh.enter_native_calls == 1u && xh.save_calls == 2u && xh.load_guest_calls == 1u &&
               xh.load_host_calls == 1u);
        assert(xh.hw_xcr0 == 1u && xh.hw_xstate_bv == 1u && xh.hw_fx_tag == 0xA5u && xh.hw_lstar == xh.host_lstar);
        syle::hv_xstate after{};
        assert(bsp->get_xstate(after) == syle::hv_status::ok && after.fxsave[0] == 0x7Cu && after.xcr0 == 3u &&
               after.xstate_bv == 2u);

        // Now run ap while bsp_pa2 is current -> must switch VMCS back to ap_pa2!
        assert(ap->run(ex) == syle::hv_status::ok);
        assert(sw.current_vmcs == ap_pa2 && sw.switch_calls == switches_before_bsp + 2u);

        // Nested L2 run must target l2_exec_vmcs_pa, NOT clobber current_vmcs back to L1 bsp_pa2,
        // NOT overwrite L1 cached RIP/RSP/RFLAGS, and reject set_msr_swap_list with busy!
        syle::hv_gprs l1_gprs{};
        l1_gprs.rip = 0x11223344ull;
        l1_gprs.rsp = 0x55667788ull;
        l1_gprs.rflags = 0x246ull;
        assert(bsp->set_regs(l1_gprs) == syle::hv_status::ok);
        syle::hv_event l1_ev{};
        l1_ev.type = syle::event_type::ext_irq;
        l1_ev.vector = 0x20u;
        assert(bsp->inject_event(l1_ev) == syle::hv_status::ok);
        constexpr uint64_t kL2ExecPa = 0x900000ull;
        assert(bsp->enter_nested_l2(0x400000ull, kL2ExecPa, false, 0u) == syle::hv_status::ok);
        sw.current_vmcs = kL2ExecPa;
        const uint32_t switches_before_l2 = sw.switch_calls;
        syle::hv_gprs dummy_gprs{};
        assert(bsp->set_regs(dummy_gprs) == syle::hv_status::busy);
        assert(bsp->set_msr_swap_list(nullptr, 0u, nullptr, 0u) == syle::hv_status::busy);
        assert(bsp->set_xstate(xs) == syle::hv_status::ok);
        assert(bsp->run(ex) == syle::hv_status::ok);
        assert(sw.current_vmcs == kL2ExecPa && sw.switch_calls == switches_before_l2);
        assert(bsp->drain_nested_l2() == syle::hv_status::ok);
        syle::hv_gprs l1_after{};
        assert(bsp->get_regs(l1_after) == syle::hv_status::ok);
        assert(l1_after.rip == 0x11223344ull && l1_after.rsp == 0x55667788ull && l1_after.rflags == 0x246ull);

        // run_with_enter (fast_enter override) must invoke override instead of default enter_native
        // while preserving typed xstate/MSR save & restore.
        static uint32_t custom_enter_calls = 0;
        custom_enter_calls = 0;
        auto custom_enter = +[](void *raw) -> bool {
            auto *h = static_cast<native_xstate_harness *>(raw);
            ++custom_enter_calls;
            return h != nullptr;
        };
        const uint32_t native_before_override = xh.enter_native_calls;
        assert(bsp->run_with_enter(ex, custom_enter) == syle::hv_status::ok);
        assert(custom_enter_calls == 1u && xh.enter_native_calls == native_before_override);
        assert(xh.hw_xcr0 == 1u && xh.hw_lstar == xh.host_lstar);

        // Bidirectional hv_gprs <-> native_gpr[15] sync on set_regs / get_regs / run.
        uint64_t native_gpr[15]{};
        bsp->on_native_bound(static_cast<void *>(&xh), native_gpr);
        syle::hv_gprs g_in{};
        g_in.rax = 0x101ull;
        g_in.rbx = 0x102ull;
        g_in.rcx = 0x103ull;
        g_in.rdx = 0x104ull;
        g_in.rsi = 0x105ull;
        g_in.rdi = 0x106ull;
        g_in.rbp = 0x107ull;
        g_in.r8 = 0x108ull;
        g_in.r15 = 0x115ull;
        g_in.rip = 0x4000ull;
        assert(bsp->set_regs(g_in) == syle::hv_status::ok);
        assert(native_gpr[0] == 0x101ull && native_gpr[1] == 0x102ull && native_gpr[2] == 0x103ull &&
               native_gpr[3] == 0x104ull && native_gpr[4] == 0x105ull && native_gpr[5] == 0x106ull &&
               native_gpr[6] == 0x107ull && native_gpr[7] == 0x108ull && native_gpr[14] == 0x115ull);
        native_gpr[0] = 0x201ull;
        native_gpr[14] = 0x215ull;
        syle::hv_gprs g_out{};
        assert(bsp->get_regs(g_out) == syle::hv_status::ok);
        assert(g_out.rax == 0x201ull && g_out.r15 == 0x215ull);
        xs.fxsave[0] = 0x5Au;
        assert(bsp->set_xstate(xs) == syle::hv_status::ok);
        native_gpr[2] = 0x303ull;
        assert(bsp->run(ex) == syle::hv_status::ok);
        bsp->on_native_bound(static_cast<void *>(&xh), nullptr);
        g_out = {};
        assert(bsp->get_regs(g_out) == syle::hv_status::ok && g_out.rcx == 0x303ull);

        // Failed native entry must still restore host xstate and host MSRs.
        xs.fxsave[0] = 0x5Au;
        assert(bsp->set_xstate(xs) == syle::hv_status::ok);
        xh.fail_enter = true;
        assert(bsp->run(ex) == syle::hv_status::hw_fault);
        assert(xh.hw_xcr0 == 1u && xh.hw_xstate_bv == 1u && xh.hw_fx_tag == 0xA5u && xh.hw_lstar == xh.host_lstar &&
               !sess0.quarantined);
        xh.fail_enter = false;

        // Failed host xstate restore after guest exit must return host_dirty and quarantine both session and vCPU.
        xh.fail_host_restore = true;
        assert(bsp->run(ex) == syle::hv_status::host_dirty);
        assert(sess0.quarantined && bsp->quarantined());
        xh.fail_host_restore = false;
        sess0.quarantined = false;

        assert(ap.destroy(mem) == syle::hv_status::ok);
        assert(bsp.destroy(mem) == syle::hv_status::ok);
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(pool.frees == pool.allocs);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }

    void test_vmx_backend_global_table_concurrency_guards() {
        // 1. pCPU table lock & ctrl_busy re-entrancy: enable_pcpu/disable_pcpu release
        //    g_pcpu_table_lock before hardware callbacks while holding ctrl_busy, so re-entrant
        //    register/enable/disable/unregister/cpu_can_bind/cpu_bind return busy without deadlock.
        struct reentrant_pcpu_ctx {
                test_vmx_pcpu_hw hw{};
                syle::vmx::backend::pcpu_transport transport{};
                syle::vmx::backend::cpu_state dummy_cpu{};
                uint32_t vmxon_checks = 0u;
                uint32_t vmxoff_checks = 0u;

                static bool vmxon(void *ctx, uint64_t pa) noexcept {
                    auto &self = *static_cast<reentrant_pcpu_ctx *>(ctx);
                    assert(syle::vmx::backend::register_pcpu(0u, self.transport) == syle::hv_status::busy);
                    assert(syle::vmx::backend::enable_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::disable_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::cpu_can_bind(self.dummy_cpu, 0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::cpu_bind(self.dummy_cpu, 0u) == syle::hv_status::busy);
                    ++self.vmxon_checks;
                    return test_vmx_pcpu_hw::vmxon(&self.hw, pa);
                }

                static bool vmxoff(void *ctx) noexcept {
                    auto &self = *static_cast<reentrant_pcpu_ctx *>(ctx);
                    assert(syle::vmx::backend::enable_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::disable_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::cpu_can_bind(self.dummy_cpu, 0u) == syle::hv_status::busy);
                    assert(syle::vmx::backend::cpu_bind(self.dummy_cpu, 0u) == syle::hv_status::busy);
                    ++self.vmxoff_checks;
                    return test_vmx_pcpu_hw::vmxoff(&self.hw);
                }
        } pctx{};

        vmx_session sess{};
        vmx_ops vmx_ops{};
        vmx_ops.context = &pctx;
        sess.memory = {&pctx.hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                       test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
        vmx_ops.physical_bits = 48u;
        vmx_ops.intel_vmx = true;
        vmx_ops.capture = [](void *ctx, vmx_host *h) noexcept {
            return test_vmx_pcpu_hw::capture(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, h);
        };
        vmx_ops.read_msr = [](void *ctx, uint32_t msr, uint64_t *val) noexcept {
            return test_vmx_pcpu_hw::read_msr(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, msr, val);
        };
        vmx_ops.vmxon = reentrant_pcpu_ctx::vmxon;
        vmx_ops.vmclear = [](void *ctx, uint64_t pa) noexcept {
            return test_vmx_pcpu_hw::vmclear(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, pa);
        };
        vmx_ops.vmptrld = [](void *ctx, uint64_t pa) noexcept {
            return test_vmx_pcpu_hw::vmptrld(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, pa);
        };
        vmx_ops.vmwrite = [](void *ctx, uint32_t field, uint64_t val) noexcept {
            return test_vmx_pcpu_hw::vmwrite(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, field, val);
        };
        vmx_ops.invept = [](void *ctx, uint64_t eptp) noexcept {
            return test_vmx_pcpu_hw::invept(&static_cast<reentrant_pcpu_ctx *>(ctx)->hw, eptp);
        };
        vmx_ops.vmxoff = reentrant_pcpu_ctx::vmxoff;
        sess.ops = vmx_ops;

        assert(syle::vmx::backend::cpu_init(pctx.dummy_cpu, 0u, 0x1000u) == syle::hv_status::ok);
        pctx.transport = {&sess, &pctx.hw, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter};
        assert(syle::vmx::backend::register_pcpu(0u, pctx.transport) == syle::hv_status::ok);
        assert(syle::vmx::backend::enable_pcpu(0u) == syle::hv_status::ok);
        assert(pctx.vmxon_checks == 1u);
        assert(syle::vmx::backend::disable_pcpu(0u) == syle::hv_status::ok);
        assert(pctx.vmxoff_checks == 1u);
        assert(syle::vmx::backend::cpu_destroy(pctx.dummy_cpu) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);

        // 2. EPT table lock & lookup_refs re-entrancy: mmu_destroy during mmu_flush callback
        //    must return busy without deadlock, leaving slot valid for subsequent destroy.
        struct reentrant_ept_ctx {
                test_ept_page_pool pool{};
                uint64_t active_root_pa = 0u;
                uint32_t destroy_attempts = 0u;

                static bool broadcast_invept(void *raw, uint16_t space_id, uint64_t eptp) noexcept {
                    auto &self = *static_cast<reentrant_ept_ctx *>(raw);
                    if (self.active_root_pa != 0u) {
                        assert(syle::vmx::backend::mmu_destroy(self.active_root_pa) == syle::hv_status::busy);
                        ++self.destroy_attempts;
                    }
                    return test_ept_page_pool::broadcast_invept(&self.pool, space_id, eptp);
                }
        } ectx{};

        syle::host_ops ops{};
        ops.pages = {&ectx.pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.broadcast_invept = reentrant_ept_ctx::broadcast_invept;
        ops.smp.ctx = &ectx;

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 9u) == syle::hv_status::ok);
        assert(mem.map(0x1000u, 0x200000u, 0x1000u, syle::mem_perm{1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::ok);
        ectx.active_root_pa = mem.root_pa();
        assert(mem.flush() == syle::hv_status::ok);
        assert(ectx.destroy_attempts == 1u);
        ectx.active_root_pa = 0u;
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(ectx.pool.free_count == ectx.pool.alloc_count);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);

        // 3. Managed stage2_space lookup_refs re-entrancy + Closing-state cpu_init fail-closed
        //    + Closing-state revoke retention across failed close + borrowed mmu.close() root clear.
        struct reentrant_stage2_ctx {
                test_ept_page_pool pool{};
                syle::vmx::backend::stage2_space *space = nullptr;
                uint64_t active_eptp = 0u;
                bool inject_closing_checks = false;
                uint32_t reentrant_checks = 0u;
                uint32_t closing_checks = 0u;
        } s2ctx{};

        syle::vmx::backend::stage2_space space{};
        s2ctx.space = &space;
        assert(space.acquire() == syle::hv_status::ok);

        const syle::vmx::ept_caps caps{48u, true, true, true, true};
        const hv_ept_pages s2_pages{
            &s2ctx,
            [](void *raw, unsigned, uint64_t) noexcept -> uint64_t {
                auto &self = *static_cast<reentrant_stage2_ctx *>(raw);
                if (self.reentrant_checks == 0u && self.space) {
                    assert(self.space->close() == syle::hv_status::busy);
                    assert(self.space->release() == syle::hv_status::busy);
                    ++self.reentrant_checks;
                }
                uint64_t hpa = 0;
                void *va = nullptr;
                if (!test_ept_page_pool::alloc_page(&self.pool, hpa, va))
                    return 0;
                std::memset(va, 0, 4096);
                return hpa;
            },
            [](void *raw, uint64_t hpa) noexcept {
                return test_ept_page_pool::map_hpa(&static_cast<reentrant_stage2_ctx *>(raw)->pool, hpa);
            },
            [](void *raw, uint64_t hpa) noexcept {
                return test_ept_page_pool::owns_hpa(&static_cast<reentrant_stage2_ctx *>(raw)->pool, hpa);
            },
        };
        const syle::vmx::ept_control s2_ctrl{
            &s2ctx,
            [](void *) noexcept {
                return true;
            },
            [](void *raw, uint64_t eptp) noexcept {
                return test_ept_page_pool::broadcast_invept(&static_cast<reentrant_stage2_ctx *>(raw)->pool, 11u, eptp);
            },
            [](void *raw) noexcept {
                auto &self = *static_cast<reentrant_stage2_ctx *>(raw);
                if (self.inject_closing_checks) {
                    self.inject_closing_checks = false;
                    // Registered root transitioning through Closing must fail closed in cpu_init
                    // rather than succeeding untracked.
                    syle::vmx::backend::cpu_state probe_cpu{};
                    assert(syle::vmx::backend::cpu_init(probe_cpu, 1u, self.active_eptp) ==
                           syle::hv_status::invalid_state);
                    assert(!probe_cpu.ept_linked());
                    // Revocation issued while Closing must be retained even when close fails and
                    // restores Active.
                    self.space->revoke_mmu();
                    ++self.closing_checks;
                    return false;
                }
                return true;
            },
            [](void *raw) noexcept {
                auto &ctx = *static_cast<reentrant_stage2_ctx *>(raw);
                auto &self = ctx.pool;
                for (size_t i = 0; i < test_ept_page_pool::kCap; ++i) {
                    if (self.in_use[i])
                        test_ept_page_pool::free_page(&self, test_ept_page_pool::hpa_of(i), self.storage[i]);
                }
                // Even after tables are released, root identity remains retained in Closing until
                // close completes, so cpu_init must still fail closed rather than attaching untracked.
                if (ctx.active_eptp != 0u) {
                    syle::vmx::backend::cpu_state probe_cpu{};
                    assert(syle::vmx::backend::cpu_init(probe_cpu, 2u, ctx.active_eptp) ==
                           syle::hv_status::invalid_state);
                    assert(!probe_cpu.ept_linked());
                    ++ctx.closing_checks;
                }
                return true;
            },
        };

        uint64_t eptp = 0u;
        assert(space.init(caps, s2_pages, s2_ctrl, eptp) == syle::hv_status::ok);
        assert(eptp != 0u && s2ctx.reentrant_checks == 1u);
        s2ctx.active_eptp = eptp;
        {
            syle::hv_mmu mmu{};
            assert(space.borrow_mmu(mmu) == syle::hv_status::ok);
            assert(mmu.bound() && mmu.root_pa() == (eptp & ~UINT64_C(0xfff)));
            // Trigger failed close during Closing: cpu_init fails closed & revoke_mmu sticks!
            s2ctx.inject_closing_checks = true;
            assert(space.close() == syle::hv_status::hw_fault);
            assert(s2ctx.closing_checks == 1u);
            assert(!mmu.bound());
            // Re-borrow succeeds because revoke_mmu during Closing cleared active_view_token.
            syle::hv_mmu mmu2{};
            assert(space.borrow_mmu(mmu2) == syle::hv_status::ok);
            assert(mmu2.try_close() && mmu2.closed());
            assert(s2ctx.closing_checks == 2u);
            assert(syle::vmx::backend::mmu_destroy(eptp & ~UINT64_C(0xfff)) == syle::hv_status::invalid_arg);
        }
        space.revoke_mmu();
        assert(space.release() == syle::hv_status::ok);
        assert(s2ctx.pool.free_count == s2ctx.pool.alloc_count);
    }

}  // namespace

int main() {
    test_mock_backend_and_shared_hvmem();
    test_dual_hv_instance_isolation();
    test_cross_lifetime_same_address_epoch_isolation();
    test_concrete_backends_honest_unsupported();
    test_vmx_backend_stage2_ept_vertical();
    test_vmx_backend_managed_stage2_space();
    test_vmx_backend_global_table_concurrency_guards();
    test_hvmem_managed_stage2_lifecycle();
    test_vmx_backend_pcpu_and_vcpu_vertical();
    test_hvmem_stage2_managed_mutual_exclusion();
    test_phase_a_cross_cpu_handoff_and_unconfirmed_quarantine();
    test_phase_a_borrowed_vmcs_single_ownership_and_unconfirmed_state();
    test_phase_b_xstate_msr_swap_nested_and_run_guards();
    test_r3_ap_vmcs_switch_and_native_xstate_run();
    {
        // Round 7 regression: (1) atomic kStateTransition rejects re-entrant run()/bind_pcpu()/unbind_pcpu()
        // during bind/unbind, and (2) msr_swap_call_fn rolls back partial VMCS writes (retryable) and
        // quarantines on rollback failure.
        struct r7_vmcs_harness {
                uint64_t vmcs_fields[4]{};  // 0:0x200a, 1:0x4014, 2:0x2006, 3:0x400e
                uint32_t fail_field{};
                bool fail_rollback{};
                bool in_fail_rollback{};
                syle::vp *reenter_cpu{};
                bool saw_run_busy{};
                bool saw_bind_busy{};
                bool saw_unbind_busy{};
                bool saw_typed_accessors_busy{};
        };

        static r7_vmcs_harness r7h{};
        r7h = {};

        struct page_pool {
                alignas(4096) uint8_t pages[16][4096]{};
                uint32_t allocs{};
                uint32_t frees{};
        } pool{};

        test_vmx_pcpu_hw hw0{};
        vmx_session sess0{};
        vmx_ops ops0{};
        sess0.memory = {&hw0, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release, test_vmx_pcpu_hw::mem_map,
                        test_vmx_pcpu_hw::mem_wb};
        ops0.physical_bits = 48u;
        ops0.intel_vmx = true;
        ops0.context = &r7h;
        static test_vmx_pcpu_hw *r7_hw = nullptr;
        r7_hw = &hw0;
        ops0.capture = [](void *, vmx_host *h) -> bool {
            return test_vmx_pcpu_hw::capture(r7_hw, h);
        };
        ops0.read_msr = [](void *, uint32_t m, uint64_t *v) -> bool {
            return test_vmx_pcpu_hw::read_msr(r7_hw, m, v);
        };
        ops0.vmxon = [](void *, uint64_t pa) -> bool {
            return test_vmx_pcpu_hw::vmxon(r7_hw, pa);
        };
        ops0.vmclear = [](void *ctx, uint64_t pa) -> bool {
            auto *h = static_cast<r7_vmcs_harness *>(ctx);
            if (h && h->reenter_cpu) {
                syle::hv_exit ex{};
                h->saw_run_busy = (h->reenter_cpu->run(ex) == syle::hv_status::busy);
                h->saw_bind_busy = (h->reenter_cpu->bind_pcpu(0u) == syle::hv_status::busy);
                h->saw_unbind_busy = (h->reenter_cpu->unbind_pcpu() == syle::hv_status::busy);
                syle::hv_gprs g{};
                syle::hv_sregs sr{};
                syle::hv_xstate xs{};
                xs.supported_mask = syle::kHvXstateCapXcr0;
                syle::hv_cpu_controls ctrl{};
                syle::hv_event ev{};
                uint64_t mval = 0u;
                h->saw_typed_accessors_busy =
                    (h->reenter_cpu->get_regs(g) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_regs(g) == syle::hv_status::busy) &&
                    (h->reenter_cpu->get_sregs(sr) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_sregs(sr) == syle::hv_status::busy) &&
                    (h->reenter_cpu->get_msr(0xc0000080u, mval) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_msr(0xc0000080u, 0u) == syle::hv_status::busy) &&
                    (h->reenter_cpu->get_xstate(xs) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_xstate(xs) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_msr_swap_list(nullptr, 0u, nullptr, 0u) == syle::hv_status::busy) &&
                    (h->reenter_cpu->set_controls(ctrl) == syle::hv_status::busy) &&
                    (h->reenter_cpu->inject_event(ev) == syle::hv_status::busy) &&
                    (h->reenter_cpu->request_irq_window(true) == syle::hv_status::busy) &&
                    (h->reenter_cpu->enter_nested_l2(0x1000u, 0x2000u) == syle::hv_status::busy) &&
                    (h->reenter_cpu->drain_nested_l2() == syle::hv_status::busy);
            }
            return test_vmx_pcpu_hw::vmclear(r7_hw, pa);
        };
        ops0.vmptrld = [](void *, uint64_t pa) -> bool {
            return test_vmx_pcpu_hw::vmptrld(r7_hw, pa);
        };
        ops0.vmwrite = [](void *ctx, uint32_t field, uint64_t val) -> bool {
            auto *h = static_cast<r7_vmcs_harness *>(ctx);
            if (h->fail_field != 0u && field == h->fail_field) {
                h->in_fail_rollback = true;
                return false;
            }
            if (h->in_fail_rollback && h->fail_rollback)
                return false;
            switch (field) {
                case 0x200au:
                    h->vmcs_fields[0] = val;
                    break;
                case 0x4014u:
                    h->vmcs_fields[1] = val;
                    break;
                case 0x2006u:
                    h->vmcs_fields[2] = val;
                    break;
                case 0x400eu:
                    h->vmcs_fields[3] = val;
                    break;
                default:
                    break;
            }
            return test_vmx_pcpu_hw::vmwrite(r7_hw, field, val);
        };
        ops0.invept = [](void *, uint64_t e) -> bool {
            return test_vmx_pcpu_hw::invept(r7_hw, e);
        };
        ops0.vmxoff = [](void *) -> bool {
            return test_vmx_pcpu_hw::vmxoff(r7_hw);
        };

        syle::vmx::backend::pcpu_transport t0{};
        t0.session = &sess0;
        sess0.ops = ops0;
        assert(syle::vmx::backend::register_pcpu(0u, t0) == syle::hv_status::ok);

        syle::host_ops hops{};
        hops.pages.ctx = &pool;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.allocs >= 16u)
                return false;
            hpa = 0x900000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs];
            ++pp.allocs;
            return true;
        };
        hops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<page_pool *>(c)->frees;
        };
        hops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            ++static_cast<page_pool *>(c)->frees;
            return true;
        };
        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool {
            return true;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 93u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 0u, mem) == syle::hv_status::ok);
        auto *cpu = &slot.cpu();

        // Verify kStateTransition rejects concurrent run/bind/unbind/typed accessors during bind_pcpu.
        r7h.reenter_cpu = cpu;
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(r7h.saw_run_busy && r7h.saw_bind_busy && r7h.saw_unbind_busy && r7h.saw_typed_accessors_busy);
        r7h.reenter_cpu = nullptr;

        // Program valid MSR swap list (1 entry, 1 exit).
        syle::hv_msr_swap_entry e1[2]{{0xc0000082u, 0u, 0x1111ull}, {0xc0000083u, 0u, 0x2222ull}};
        assert(cpu->set_msr_swap_list(e1, 1u, e1, 1u) == syle::hv_status::ok);
        const uint64_t orig_entry_pa = r7h.vmcs_fields[0];
        const uint64_t orig_exit_pa = r7h.vmcs_fields[2];
        assert(orig_entry_pa != 0u && r7h.vmcs_fields[1] == 1u && orig_exit_pa != 0u && r7h.vmcs_fields[3] == 1u);

        // Partial vmwrite failure on 3rd field (0x2006) must roll back fields 0 & 1 and remain retryable.
        r7h.fail_field = 0x2006u;
        r7h.fail_rollback = false;
        r7h.in_fail_rollback = false;
        assert(cpu->set_msr_swap_list(e1, 2u, e1, 2u) == syle::hv_status::hw_fault);
        assert(!sess0.quarantined);
        assert(r7h.vmcs_fields[0] == orig_entry_pa && r7h.vmcs_fields[1] == 1u && r7h.vmcs_fields[2] == orig_exit_pa &&
               r7h.vmcs_fields[3] == 1u);

        // Retry after rollback succeeds.
        r7h.fail_field = 0u;
        r7h.in_fail_rollback = false;
        assert(cpu->set_msr_swap_list(e1, 2u, e1, 2u) == syle::hv_status::ok);
        assert(r7h.vmcs_fields[1] == 2u && r7h.vmcs_fields[3] == 2u);

        // Partial vmwrite failure WITH rollback failure must quarantine session until destroy_cpu recovers it.
        r7h.fail_field = 0x2006u;
        r7h.fail_rollback = true;
        r7h.in_fail_rollback = false;
        assert(cpu->set_msr_swap_list(e1, 1u, e1, 1u) == syle::hv_status::hw_fault);
        assert(sess0.quarantined && cpu->quarantined());
        assert(cpu->bind_pcpu(0u) == syle::hv_status::invalid_state);
        {
            syle::hv_gprs qg{};
            syle::hv_sregs qsr{};
            syle::hv_xstate qxs{};
            qxs.supported_mask = syle::kHvXstateCapXcr0;
            syle::hv_cpu_controls qctrl{};
            syle::hv_event qev{};
            assert(cpu->set_regs(qg) == syle::hv_status::invalid_state);
            assert(cpu->set_sregs(qsr) == syle::hv_status::invalid_state);
            assert(cpu->set_msr(0xc0000080u, 0u) == syle::hv_status::invalid_state);
            assert(cpu->set_xstate(qxs) == syle::hv_status::invalid_state);
            assert(cpu->set_msr_swap_list(e1, 1u, e1, 1u) == syle::hv_status::invalid_state);
            assert(cpu->set_controls(qctrl) == syle::hv_status::invalid_state);
            assert(cpu->inject_event(qev) == syle::hv_status::invalid_state);
            assert(cpu->request_irq_window(true) == syle::hv_status::invalid_state);
            assert(cpu->enter_nested_l2(0x1000u, 0x2000u) == syle::hv_status::invalid_state);
        }
        r7h.fail_field = 0u;
        r7h.fail_rollback = false;
        r7h.in_fail_rollback = false;
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!sess0.quarantined);
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(pool.frees == pool.allocs);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }
    {
        // Round 8 regression: cross-pCPU migration & unbind must reset native_resume = 0 after VMCLEAR
        // and reprogram target pCPU VMCS host-state fields from target sess.host.
        struct r8_host_rec {
                uint64_t cs{};
                uint64_t cr0{};
                uint64_t cr3{};
                uint64_t gs_base{};
                uint64_t tr_base{};
                uint64_t gdt_base{};
                uint64_t idt_base{};
                uint64_t guest_cr0{};
                uint64_t guest_cr3{};
                uint64_t guest_efer{};
                uint64_t guest_cs_sel{};
                uint64_t prim_ctrl{};
                uint64_t sec_ctrl{};
                uint32_t vmclear_calls{};
                uint32_t fault_rebind_calls{};
        };

        static volatile uint64_t r8_fault_slots[2]{};
        static test_native_ctx r8_nat{};
        r8_nat = {};
        static r8_host_rec rec[2]{};
        rec[0] = {};
        rec[1] = {};

        struct page_pool {
                alignas(4096) uint8_t pages[16][4096]{};
                uint32_t allocs{};
                uint32_t frees{};
        } pool{};

        test_vmx_pcpu_hw hw[2]{};
        static test_vmx_pcpu_hw *r8_hw[2]{};
        r8_hw[0] = &hw[0];
        r8_hw[1] = &hw[1];
        vmx_session sess[2]{};
        vmx_ops ops[2]{};
        static uint32_t active_pcpu = 0u;
        active_pcpu = 0u;

        static uint32_t r10_fail_vmread_field = 0u;
        static bool r10_fail_switch_vmcs = false;
        static bool r11_force_call_busy = false;
        static uint64_t r10_cur_vmcs[2]{};
        static uint32_t r10_vmclear_count[2]{};
        static uint32_t r12_fail_vmwrite_field = 0u;
        static uint32_t r12_fail_vmwrite_hits = 0u;
        static uint32_t r12_force_call_busy_pcpu = UINT32_MAX;
        static constexpr uint64_t kExtraPrimBits =
            (UINT64_C(1) << 12) | (UINT64_C(1) << 19) | (UINT64_C(1) << 20) | (UINT64_C(1) << 25);
        static constexpr uint64_t kExtraSecBits =
            (UINT64_C(1) << 3) | (UINT64_C(1) << 5) | (UINT64_C(1) << 7) | (UINT64_C(1) << 12);
        for (unsigned i = 0; i < 2u; ++i) {
            sess[i].memory = {&hw[i], test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            ops[i].physical_bits = 48u;
            ops[i].intel_vmx = true;
            ops[i].context = reinterpret_cast<void *>(static_cast<uintptr_t>(i));
            ops[i].capture = [](void *ctx, vmx_host *h) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (!test_vmx_pcpu_hw::capture(r8_hw[idx], h))
                    return false;
                h->cs = static_cast<uint16_t>(0x08u + idx * 0x10u);
                h->cr0 = idx ? 0x80010033ull : 0x80050033ull;
                h->cr3 = 0x100000ull * (idx + 1u);
                h->gs_base = 0xffff800000001000ull + idx * 0x2000ull;
                h->tr_base = 0xffff800000010000ull + idx * 0x1000ull;
                h->gdt_base = 0xffff800000020000ull + idx * 0x1000ull;
                h->idt_base = 0xffff800000030000ull + idx * 0x1000ull;
                return true;
            };
            ops[i].read_msr = [](void *ctx, uint32_t m, uint64_t *v) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (m == 0xc0000101u) {
                    *v = 0xffff800000001000ull + idx * 0x2000ull;
                    return true;
                }
                return test_vmx_pcpu_hw::read_msr(r8_hw[idx], m, v);
            };
            ops[i].vmxon = [](void *ctx, uint64_t pa) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                return test_vmx_pcpu_hw::vmxon(r8_hw[idx], pa);
            };
            ops[i].vmwrite = [](void *ctx, uint32_t field, uint64_t val) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (r12_fail_vmwrite_field != 0u &&
                    (field == r12_fail_vmwrite_field ||
                     (r12_fail_vmwrite_field == 0xffffffffu &&
                      (field == 0x401eu || (field == 0x4002u && r12_fail_vmwrite_hits++ > 0u)))))
                    return false;
                switch (field) {
                    case 0x0c02u:
                        rec[idx].cs = val;
                        break;
                    case 0x6c00u:
                        rec[idx].cr0 = val;
                        break;
                    case 0x6c02u:
                        rec[idx].cr3 = val;
                        break;
                    case 0x6c08u:
                        rec[idx].gs_base = val;
                        break;
                    case 0x6c0au:
                        rec[idx].tr_base = val;
                        break;
                    case 0x6c0cu:
                        rec[idx].gdt_base = val;
                        break;
                    case 0x6c0eu:
                        rec[idx].idt_base = val;
                        break;
                    case 0x6800u:
                        rec[idx].guest_cr0 = val;
                        break;
                    case 0x6802u:
                        rec[idx].guest_cr3 = val;
                        break;
                    case 0x2806u:
                        rec[idx].guest_efer = val;
                        break;
                    case 0x0802u:
                        rec[idx].guest_cs_sel = val;
                        break;
                    case 0x4002u:
                        rec[idx].prim_ctrl = val;
                        break;
                    case 0x401eu:
                        rec[idx].sec_ctrl = val;
                        break;
                    default:
                        break;
                }
                return test_vmx_pcpu_hw::vmwrite(r8_hw[idx], field, val);
            };
            ops[i].invept = [](void *ctx, uint64_t e) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                return test_vmx_pcpu_hw::invept(r8_hw[idx], e);
            };
            ops[i].vmxoff = [](void *ctx) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                return test_vmx_pcpu_hw::vmxoff(r8_hw[idx]);
            };

            syle::vmx::backend::pcpu_transport tr{};
            tr.session = &sess[i];
            tr.run_ctx = reinterpret_cast<void *>(static_cast<uintptr_t>(i));
            r10_fail_vmread_field = 0u;
            r10_fail_switch_vmcs = false;
            r11_force_call_busy = false;
            r12_fail_vmwrite_field = 0u;
            r12_fail_vmwrite_hits = 0u;
            r12_force_call_busy_pcpu = UINT32_MAX;
            r10_cur_vmcs[i] = 0u;
            r10_vmclear_count[i] = 0u;
            ops[i].vmclear = [](void *ctx, uint64_t pa) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                ++rec[idx].vmclear_calls;
                ++r10_vmclear_count[idx];
                if (r10_cur_vmcs[idx] == pa)
                    r10_cur_vmcs[idx] = 0u;
                return test_vmx_pcpu_hw::vmclear(r8_hw[idx], pa);
            };
            ops[i].vmptrld = [](void *ctx, uint64_t pa) -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (!test_vmx_pcpu_hw::vmptrld(r8_hw[idx], pa))
                    return false;
                r10_cur_vmcs[idx] = pa;
                return true;
            };
            // Register the same selection/clear operations that update the
            // hardware model observed by current_vmcs, including pCPU 0.
            sess[i].ops = ops[i];
            tr.current_vmcs = [](void *ctx) noexcept -> uint64_t {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                return r10_cur_vmcs[idx];
            };
            tr.switch_vmcs = [](void *ctx, uint64_t, uint64_t to_pa) noexcept -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (r10_fail_switch_vmcs)
                    return false;
                r10_cur_vmcs[idx] = to_pa;
                return true;
            };
            tr.vmread = [](void *ctx, uint32_t field, uint64_t *out) noexcept -> bool {
                const unsigned idx = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
                if (r10_fail_vmread_field != 0u && field == r10_fail_vmread_field)
                    return false;
                if (idx == 0u) {
                    switch (field) {
                        case 0x6800u:
                            *out = 0x80050033ull;
                            return true;
                        case 0x6802u:
                            *out = 0x555000ull;
                            return true;
                        case 0x2806u:
                            *out = 0xd01ull;
                            return true;
                        case 0x0802u:
                            *out = 0x33u;
                            return true;
                        case 0x4002u:
                            *out = (UINT64_C(1) << 31) | (UINT64_C(1) << 2) | (UINT64_C(1) << 7) | kExtraPrimBits;
                            return true;
                        case 0x401eu:
                            *out = (UINT64_C(1) << 1) | (UINT64_C(1) << 0) | kExtraSecBits;
                            return true;
                        default:
                            *out = 0u;
                            return true;
                    }
                }
                if (field == 0x4002u) {
                    *out = rec[idx].prim_ctrl;
                    return true;
                }
                if (field == 0x401eu) {
                    *out = rec[idx].sec_ctrl;
                    return true;
                }
                *out = 0u;
                return true;
            };
            tr.rebind_native_fault = [](void *nctx, uint32_t target_pcpu) noexcept -> bool {
                auto *n = static_cast<test_native_ctx *>(nctx);
                if (!n || target_pcpu >= 2u)
                    return false;
                ++rec[target_pcpu].fault_rebind_calls;
                n->fault_slot = &r8_fault_slots[target_pcpu];
                return true;
            };
            assert(syle::vmx::backend::register_pcpu(i, tr) == syle::hv_status::ok);
        }

        syle::host_ops hops{};
        hops.pages.ctx = &pool;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<page_pool *>(c);
            if (pp.allocs >= 16u)
                return false;
            hpa = 0xa00000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs];
            ++pp.allocs;
            return true;
        };
        hops.pages.free_page = [](void *c, uint64_t, void *) noexcept {
            ++static_cast<page_pool *>(c)->frees;
        };
        hops.pages.try_free_page = [](void *c, uint64_t, void *) noexcept -> bool {
            ++static_cast<page_pool *>(c)->frees;
            return true;
        };
        hops.smp.current_pcpu = [](void *) noexcept -> uint32_t {
            return active_pcpu;
        };
        hops.smp.call_on_pcpu = [](void *, uint32_t target, bool (*fn)(void *) noexcept, void *arg,
                                   uint64_t) noexcept -> syle::smp_call_status {
            if (r11_force_call_busy || target == r12_force_call_busy_pcpu)
                return syle::smp_call_status::busy;
            const uint32_t saved = active_pcpu;
            active_pcpu = target;
            const bool ok = fn(arg);
            active_pcpu = saved;
            return ok ? syle::smp_call_status::ok : syle::smp_call_status::failed;
        };
        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool {
            return true;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        active_pcpu = 0u;
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        active_pcpu = 1u;
        assert(host_hv.enable_on_cpu(1u) == syle::hv_status::ok);
        active_pcpu = 0u;
        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 94u) == syle::hv_status::ok);
        syle::test::cpu_fixture slot{};
        assert(slot.make(host_hv, 0u, mem) == syle::hv_status::ok);
        auto *cpu = &slot.cpu();

        r8_nat.resume = 1u;
        cpu->on_native_bound(&r8_nat, r8_nat.gpr, &r8_nat.resume);

        // Bind to pCPU 0: must reset native_resume to 0, rebind fault_slot to pCPU 0, and write pCPU 0 host state.
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(r8_nat.resume == 0u && r8_nat.fault_slot == &r8_fault_slots[0] && rec[0].fault_rebind_calls == 1u);
        assert(rec[0].cs == 0x08u && rec[0].cr0 == 0x80050033ull && rec[0].cr3 == 0x100000ull &&
               rec[0].gs_base == 0xffff800000001000ull && rec[0].tr_base == 0xffff800000010000ull &&
               rec[0].gdt_base == 0xffff800000020000ull && rec[0].idt_base == 0xffff800000030000ull);

        // Simulate VMLAUNCH having set native_resume = 1, then migrate to pCPU 1:
        // must snapshot live Guest VMCS sregs/controls from pCPU 0 before VMCLEAR,
        // replay them onto pCPU 1, reset native_resume = 0, and switch fault_slot to pCPU 1.
        r8_nat.resume = 1u;
        assert(cpu->bind_pcpu(1u) == syle::hv_status::ok);
        assert(r8_nat.resume == 0u && r8_nat.fault_slot == &r8_fault_slots[1] && rec[1].fault_rebind_calls == 1u);
        assert(rec[1].cs == 0x18u && rec[1].cr0 == 0x80010033ull && rec[1].cr3 == 0x200000ull &&
               rec[1].gs_base == 0xffff800000003000ull && rec[1].tr_base == 0xffff800000011000ull &&
               rec[1].gdt_base == 0xffff800000021000ull && rec[1].idt_base == 0xffff800000031000ull);
        assert(rec[1].guest_cr0 == 0x80050033ull && rec[1].guest_cr3 == 0x555000ull && rec[1].guest_efer == 0xd01ull &&
               rec[1].guest_cs_sel == 0x33u);
        assert((rec[1].prim_ctrl & (UINT64_C(1) << 2)) != 0u && (rec[1].prim_ctrl & (UINT64_C(1) << 7)) != 0u &&
               (rec[1].prim_ctrl & kExtraPrimBits) == kExtraPrimBits && (rec[1].sec_ctrl & (UINT64_C(1) << 0)) != 0u &&
               (rec[1].sec_ctrl & kExtraSecBits) == kExtraSecBits);
        // Round 10/11 regression: toggling irq_window and calling set_controls must perform live VMCS
        // read-modify-write and preserve independently-set timer/production control bits (e.g. bit 22).
        active_pcpu = 1u;
        static constexpr uint64_t kLiveTimerBit = UINT64_C(1) << 22;
        rec[1].prim_ctrl |= kLiveTimerBit;
        assert(cpu->request_irq_window(false) == syle::hv_status::ok);
        assert((rec[1].prim_ctrl & (UINT64_C(1) << 2)) == 0u &&
               (rec[1].prim_ctrl & (kExtraPrimBits | kLiveTimerBit)) == (kExtraPrimBits | kLiveTimerBit));
        syle::hv_cpu_controls apicv_ctrl{};
        apicv_ctrl.enable_apicv = true;
        assert(cpu->set_controls(apicv_ctrl) == syle::hv_status::unsupported);
        syle::hv_cpu_controls next_ctrl{};
        next_ctrl.intercept_hlt = true;
        next_ctrl.intercept_cr3 = true;
        assert(cpu->set_controls(next_ctrl) == syle::hv_status::ok);
        assert((rec[1].prim_ctrl & (kExtraPrimBits | kLiveTimerBit)) == (kExtraPrimBits | kLiveTimerBit) &&
               (rec[1].sec_ctrl & kExtraSecBits) == kExtraSecBits && (rec[1].sec_ctrl & UINT64_C(1)) == 0u);
        // Round 12 regression: second vmwrite (secondary controls) failure must roll back primary controls.
        const uint64_t pri_before_sec_fail = rec[1].prim_ctrl;
        syle::hv_cpu_controls fail_sec_ctrl = next_ctrl;
        fail_sec_ctrl.intercept_hlt = false;
        r12_fail_vmwrite_field = 0x401eu;
        assert(cpu->set_controls(fail_sec_ctrl) == syle::hv_status::hw_fault);
        r12_fail_vmwrite_field = 0u;
        assert(rec[1].prim_ctrl == pri_before_sec_fail && !sess[1].quarantined);
        active_pcpu = 0u;
        syle::hv_sregs migrated_sregs{};
        assert(cpu->get_sregs(migrated_sregs) == syle::hv_status::ok && migrated_sregs.cr3 == 0x555000ull &&
               migrated_sregs.cs.selector == 0x33u && migrated_sregs.efer == 0xd01ull);

        // Round 10 regression: fail-closed migration refusal on live vmread failure or unconfirmed source VMCS.
        const uint32_t clears_before_fail = r10_vmclear_count[1];
        r10_fail_vmread_field = 0x6802u;
        assert(cpu->bind_pcpu(0u) == syle::hv_status::busy);
        assert(r10_vmclear_count[1] == clears_before_fail && cpu->bound_pcpu() == 1 && !cpu->quarantined());
        r10_fail_vmread_field = 0u;

        // Unconfirmed source VMCS (different current_vmcs + switch_vmcs fails): must refuse without VMCLEAR.
        const uint64_t saved_cur1 = r10_cur_vmcs[1];
        r10_cur_vmcs[1] = 0xdeadbeef000ull;
        r10_fail_switch_vmcs = true;
        assert(cpu->bind_pcpu(0u) == syle::hv_status::busy);
        assert(r10_vmclear_count[1] == clears_before_fail && cpu->bound_pcpu() == 1 && !cpu->quarantined());
        r10_fail_switch_vmcs = false;
        r10_cur_vmcs[1] = saved_cur1;

        // Round 11 regression: pre-dispatch AP busy during migration must return busy without quarantining.
        r11_force_call_busy = true;
        assert(cpu->bind_pcpu(0u) == syle::hv_status::busy);
        assert(r10_vmclear_count[1] == clears_before_fail && cpu->bound_pcpu() == 1 && !cpu->quarantined());
        r11_force_call_busy = false;

        // Round 14 regression: a vCPU whose VMCS is actively borrowed by its source pCPU session
        // (production BSP IRQ/E1 owner) must refuse cross-pCPU migration fail-closed (busy) before
        // any VMCLEAR, leaving the borrowed session record intact until released.
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok && cpu->bound_pcpu() == 0);
        const uint64_t bsp_borrowed_pa = cpu->vmcs_pa();
        assert(bsp_borrowed_pa != 0u);
        sess[0].vmcs.page = bsp_borrowed_pa;
        sess[0].vmcs.borrowed = true;
        sess[0].vmcs.detached = false;
        sess[0].ready = true;
        const uint32_t clears0_before_borrow_mig = r10_vmclear_count[0];
        assert(cpu->bind_pcpu(1u) == syle::hv_status::busy);
        assert(r10_vmclear_count[0] == clears0_before_borrow_mig && cpu->bound_pcpu() == 0 && !cpu->quarantined());
        assert(sess[0].vmcs.page == bsp_borrowed_pa && sess[0].vmcs.borrowed && !sess[0].vmcs.detached &&
               sess[0].ready);

        // Once the borrowed session is released, destination AP busy after unbinding source pCPU
        // must restore source pCPU binding cleanly, and subsequent migration succeeds.
        sess[0].vmcs.page = 0u;
        sess[0].vmcs.borrowed = false;
        sess[0].vmcs.detached = true;
        sess[0].ready = false;
        r12_force_call_busy_pcpu = 1u;
        assert(cpu->bind_pcpu(1u) == syle::hv_status::busy);
        r12_force_call_busy_pcpu = UINT32_MAX;
        assert(cpu->bound_pcpu() == 0 && !cpu->quarantined());
        assert(cpu->bind_pcpu(1u) == syle::hv_status::ok && cpu->bound_pcpu() == 1);

        // Simulate VMLAUNCH on pCPU 1, then unbind: native_resume must reset to 0.
        r8_nat.resume = 1u;
        assert(cpu->unbind_pcpu() == syle::hv_status::ok);
        assert(r8_nat.resume == 0u);

        // Round 10 regression: shared pCPU session quarantine must reject get_regs/get_sregs/get_msr/run
        // on a sibling vCPU bound to the same physical pCPU.
        syle::test::cpu_fixture slot2{};
        assert(slot2.make(host_hv, 1u, mem) == syle::hv_status::ok);
        auto *cpu2 = &slot2.cpu();
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(cpu2->bind_pcpu(0u) == syle::hv_status::ok);
        sess[0].quarantined = true;
        assert(cpu2->quarantined());
        syle::hv_gprs q_gprs{};
        syle::hv_sregs q_sregs{};
        syle::hv_xstate q_xs{};
        syle::hv_exit q_exit{};
        uint64_t q_msr = 0u;
        assert(cpu2->get_regs(q_gprs) == syle::hv_status::invalid_state);
        assert(cpu2->set_regs(q_gprs) == syle::hv_status::invalid_state);
        assert(cpu2->get_sregs(q_sregs) == syle::hv_status::invalid_state);
        assert(cpu2->set_sregs(q_sregs) == syle::hv_status::invalid_state);
        assert(cpu2->get_msr(0xc0000081u, q_msr) == syle::hv_status::invalid_state);
        assert(cpu2->set_msr(0xc0000081u, 0u) == syle::hv_status::invalid_state);
        assert(cpu2->get_xstate(q_xs) == syle::hv_status::invalid_state);
        assert(cpu2->run(q_exit) == syle::hv_status::invalid_state);
        sess[0].quarantined = false;
        assert(!cpu2->quarantined() && cpu2->get_regs(q_gprs) == syle::hv_status::ok);

        // Round 13 regression: control write + primary rollback both failing must quarantine
        // AND track pending VMCS owner so destroy() -> cpu_unbind_for_destroy() can VMCLEAR and recover.
        active_pcpu = 0u;
        r10_cur_vmcs[0] = cpu2->vmcs_pa();
        syle::hv_cpu_controls dbl_fail_ctrl{};
        dbl_fail_ctrl.intercept_hlt = true;
        r12_fail_vmwrite_hits = 0u;
        r12_fail_vmwrite_field = 0xffffffffu;
        assert(cpu2->set_controls(dbl_fail_ctrl) == syle::hv_status::hw_fault);
        r12_fail_vmwrite_field = 0u;
        assert(sess[0].quarantined && cpu2->quarantined());
        assert(cpu2->set_controls(dbl_fail_ctrl) == syle::hv_status::invalid_state);
        assert(slot2.destroy(mem) == syle::hv_status::ok);
        assert(!slot2.active() && !sess[0].quarantined);

        // Phase C1 / R14 tail regression: fixed-owner pCPU pin blocks cross-pCPU migration and unbind_pcpu()
        // while allowing idempotent bind_pcpu(same), explicit unpin, and destroy() teardown while pinned.
        assert(cpu->bound_pcpu() == 0 && !cpu->pcpu_pinned());
        assert(cpu->pin_pcpu(true) == syle::hv_status::ok && cpu->pcpu_pinned());
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(cpu->bind_pcpu(1u) == syle::hv_status::busy && cpu->bound_pcpu() == 0);
        assert(cpu->unbind_pcpu() == syle::hv_status::busy && cpu->bound_pcpu() == 0);
        assert(cpu->pin_pcpu(false) == syle::hv_status::ok && !cpu->pcpu_pinned());
        assert(cpu->unbind_pcpu() == syle::hv_status::ok && cpu->bound_pcpu() == -1);
        assert(cpu->pin_pcpu(true) == syle::hv_status::invalid_state && !cpu->pcpu_pinned());
        assert(cpu->bind_pcpu(1u) == syle::hv_status::ok && cpu->bound_pcpu() == 1);
        assert(cpu->pin_pcpu(true) == syle::hv_status::ok && cpu->pcpu_pinned());
        assert(cpu->bind_pcpu(0u) == syle::hv_status::busy && cpu->bound_pcpu() == 1);
        // v13 regression: sync_nested_l2_vmcs_ctx + L2 exit state capture + L2 vmclear
        {
            syle::hv_nested_l2_ctx l2_ctx{};
            l2_ctx.gprs.rax = 0x1111222233334444ull;
            l2_ctx.gprs.rip = 0x400000ull;
            l2_ctx.gprs.rsp = 0x401000ull;
            l2_ctx.gprs.rflags = 0x2ull;
            l2_ctx.sregs.cr0 = 0x80050033ull;
            l2_ctx.sregs.cr3 = 0x500000ull;
            l2_ctx.sregs.cr4 = 0x2000ull;
            l2_ctx.sregs.efer = 0x500ull;
            l2_ctx.exception_bitmap = 0x00004002u;
            l2_ctx.cr0_mask = 0x1u;
            l2_ctx.cr4_mask = 0x2000u;
            l2_ctx.cr0_read_shadow = 0x80050033ull;
            l2_ctx.cr4_read_shadow = 0x2000ull;
            l2_ctx.has_controls = true;
            l2_ctx.pin_controls = 0u;
            l2_ctx.exit_controls = 0u;
            l2_ctx.entry_controls = 0u;
            const uint64_t l2_vmcs_pa = 0x800000ull;
            active_pcpu = 1u;
            assert(cpu->sync_nested_l2_vmcs_ctx(l2_vmcs_pa, l2_ctx) == syle::hv_status::ok);
            assert(cpu->enter_nested_l2(0x700000ull, l2_vmcs_pa, false, 0u) == syle::hv_status::ok);
            assert(cpu->nested_l2_active());

            active_pcpu = 1u;
            r10_cur_vmcs[1] = l2_vmcs_pa;
            // Verify drain_nested_l2 & clear_nested_l2_vmcs while L2 is active/inactive
            assert(cpu->get_nested_l2_state(l2_ctx.gprs, l2_ctx.sregs) == syle::hv_status::invalid_state);
            assert(cpu->drain_nested_l2() == syle::hv_status::ok);
            assert(!cpu->nested_l2_active());

            assert(cpu->clear_nested_l2_vmcs(l2_vmcs_pa) == syle::hv_status::ok);
        }
        assert(slot.destroy(mem) == syle::hv_status::ok);
        assert(!slot.active());
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        active_pcpu = 1u;
        assert(host_hv.disable_on_cpu(1u) == syle::hv_status::ok);
        active_pcpu = 0u;
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(pool.frees == pool.allocs);
        assert(syle::vmx::backend::unregister_pcpu(1u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);

        // v13 regression: L2 run() captures GPRs/sregs/activity/interruptibility into get_nested_l2_state()
        {
            sess[0] = {};
            sess[0].ops = ops[0];
            sess[0].memory = {&hw[0], test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            syle::vmx::backend::pcpu_transport tr{};
            tr.session = &sess[0];
            tr.run_ctx = reinterpret_cast<void *>(uintptr_t(0));
            tr.enter = [](void *) noexcept -> bool {
                return true;
            };
            tr.vmread = [](void *, uint32_t field, uint64_t *out) noexcept -> bool {
                switch (field) {
                    case 0x4402u:
                        *out = 12u;
                        return true;
                    case 0x440cu:
                        *out = 1u;
                        return true;
                    case 0x440eu:
                        *out = 0x1234u;
                        return true;
                    case 0x681eu:
                        *out = 0x400001ull;
                        return true;
                    case 0x681cu:
                        *out = 0x401000ull;
                        return true;
                    case 0x6820u:
                        *out = 0x202ull;
                        return true;
                    case 0x4826u:
                        *out = 1u;
                        return true;
                    case 0x4824u:
                        *out = 0u;
                        return true;
                    case 0x4820u:
                        *out = 0x10000u;
                        return true;  // LDTR Unusable bit (bit 16)
                    case 0x4002u:
                        *out = (UINT64_C(1) << 31) | (UINT64_C(1) << 2) | (UINT64_C(1) << 7);
                        return true;
                    case 0x401eu:
                        *out = (UINT64_C(1) << 1) | (UINT64_C(1) << 0);
                        return true;
                    default:
                        *out = 0u;
                        return true;
                }
            };
            pool = {};
            active_pcpu = 0u;
            assert(syle::vmx::backend::register_pcpu(0u, tr) == syle::hv_status::ok);
            assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
            syle::test::memory_fixture l2_mem;
            assert(l2_mem.init(host_hv, 1u) == syle::hv_status::ok);
            syle::test::cpu_fixture l2_slot;
            assert(l2_slot.make(host_hv, 0u, l2_mem) == syle::hv_status::ok);
            auto &l2_cpu = l2_slot.cpu();
            assert(l2_cpu.bind_pcpu(0u) == syle::hv_status::ok);

            syle::hv_nested_l2_ctx ctx{};
            ctx.gprs.rip = 0x400000ull;
            ctx.gprs.rsp = 0x401000ull;
            ctx.gprs.rflags = 0x2ull;
            ctx.sregs.cr0 = 0x80050033ull;
            ctx.sregs.cr3 = 0x500000ull;
            ctx.sregs.cr4 = 0x2000ull;
            ctx.exception_bitmap = 0x4002u;
            const uint64_t l2_vmcs_pa = 0x900000ull;
            assert(l2_cpu.sync_nested_l2_vmcs_ctx(l2_vmcs_pa, ctx) == syle::hv_status::ok);
            assert(l2_cpu.enter_nested_l2(0x800000ull, l2_vmcs_pa, false, 0u) == syle::hv_status::ok);
            syle::hv_exit ex{};
            assert(l2_cpu.run(ex) == syle::hv_status::ok);
            assert(ex.raw_reason == 12u && ex.insn_info == 0x1234u);
            syle::hv_gprs cap_g{};
            syle::hv_sregs cap_s{};
            uint32_t cap_act = 0u, cap_intr = 99u;
            assert(l2_cpu.get_nested_l2_state(cap_g, cap_s, &cap_act, &cap_intr) == syle::hv_status::ok);
            assert(cap_g.rip == 0x400001ull && cap_g.rflags == 0x202ull && cap_act == 1u && cap_intr == 0u &&
                   cap_s.ldtr.attr == 0x10000u);
            assert(l2_cpu.drain_nested_l2() == syle::hv_status::ok);
            assert(l2_cpu.clear_nested_l2_vmcs(l2_vmcs_pa) == syle::hv_status::ok);

            assert(l2_slot.destroy(l2_mem) == syle::hv_status::ok);
            assert(l2_mem.destroy(host_hv) == syle::hv_status::ok);
            assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
            assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        }

        // v15 regression: failed L2 VM-entry (exit reason bit 31) does NOT set l2_launched or capture L2 state
        {
            sess[0] = {};
            sess[0].ops = ops[0];
            sess[0].memory = {&hw[0], test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                              test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
            uint8_t saw_resume[2]{0xffu, 0xffu};
            uint32_t call_idx = 0u;

            struct fail_entry_ctx {
                    uint8_t *saw_resume;
                    uint32_t *call_idx;
            } fctx{saw_resume, &call_idx};

            syle::vmx::backend::pcpu_transport tr{};
            tr.session = &sess[0];
            sess[0].ops = ops[0];
            tr.run_ctx = &fctx;
#ifdef SYLE_PERF
            static unsigned observed = 0;
            tr.observe_entry = [](void *, uint32_t cpu, syle::entry_phase phase, uint32_t code) noexcept {
                using enum syle::entry_phase;
                constexpr syle::entry_phase expected[]{before, after, before, after, confirmed_exit};
                assert(cpu == 0 && observed < 5 && expected[observed++] == phase);
                assert(code == (phase == confirmed_exit ? 12u : 0u));
            };
#endif
            tr.enter = [](void *) noexcept -> bool {
                return true;
            };
            tr.vmread = [](void *raw, uint32_t field, uint64_t *out) noexcept -> bool {
                auto *fc = static_cast<fail_entry_ctx *>(raw);
                if (field == 0x4402u) {
                    *out = (*fc->call_idx == 0u) ? UINT64_C(0x80000021) : UINT64_C(12);
                    ++(*fc->call_idx);
                    return true;
                }
                if (field == 0x4002u) {
                    *out = (UINT64_C(1) << 31) | (UINT64_C(1) << 2) | (UINT64_C(1) << 7);
                    return true;
                }
                if (field == 0x401eu) {
                    *out = (UINT64_C(1) << 1) | (UINT64_C(1) << 0);
                    return true;
                }
                if (field == 0x681eu) {
                    *out = 0x500123ull;
                    return true;
                }
                *out = 0u;
                return true;
            };
            pool = {};
            active_pcpu = 0u;
            assert(syle::vmx::backend::register_pcpu(0u, tr) == syle::hv_status::ok);
            assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
            syle::test::memory_fixture l2_mem;
            assert(l2_mem.init(host_hv, 1u) == syle::hv_status::ok);
            syle::test::cpu_fixture l2_slot;
            assert(l2_slot.make(host_hv, 0u, l2_mem) == syle::hv_status::ok);
            auto &l2_cpu = l2_slot.cpu();
            assert(l2_cpu.bind_pcpu(0u) == syle::hv_status::ok);

            syle::hv_nested_l2_ctx ctx{};
            ctx.gprs.rip = 0x500000ull;
            ctx.sregs.cr0 = 0x80050033ull;
            ctx.sregs.cr3 = 0x500000ull;
            ctx.sregs.cr4 = 0x2000ull;
            const uint64_t l2_vmcs_pa = 0x910000ull;
            assert(l2_cpu.sync_nested_l2_vmcs_ctx(l2_vmcs_pa, ctx) == syle::hv_status::ok);
            assert(l2_cpu.enter_nested_l2(0x800000ull, l2_vmcs_pa, false, 0u) == syle::hv_status::ok);
            syle::hv_exit ex{};
            assert(l2_cpu.run(ex) == syle::hv_status::ok);
            assert(ex.raw_reason == UINT32_C(0x80000021));
#ifdef SYLE_PERF
            assert(observed == 2);
#endif
            syle::hv_gprs cap_g{};
            syle::hv_sregs cap_s{};
            assert(l2_cpu.get_nested_l2_state(cap_g, cap_s) != syle::hv_status::ok);
            assert(l2_cpu.drain_nested_l2() == syle::hv_status::ok);
            // Re-entering same L2 VMCS must still start with l2_launched == false (VMLAUNCH, not VMRESUME)
            assert(l2_cpu.enter_nested_l2(0x800000ull, l2_vmcs_pa, false, 0u) == syle::hv_status::ok);
            assert(l2_cpu.run(ex) == syle::hv_status::ok);
            assert(ex.raw_reason == 12u);
#ifdef SYLE_PERF
            assert(observed == 5);
#endif
            assert(l2_cpu.get_nested_l2_state(cap_g, cap_s) == syle::hv_status::ok);
            assert(cap_g.rip == 0x500123ull);
            assert(l2_cpu.drain_nested_l2() == syle::hv_status::ok);
            assert(l2_cpu.clear_nested_l2_vmcs(l2_vmcs_pa) == syle::hv_status::ok);

            assert(l2_slot.destroy(l2_mem) == syle::hv_status::ok);
            assert(l2_mem.destroy(host_hv) == syle::hv_status::ok);
            assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
            assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        }
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
    }
    // v16 regression: nvmx_failed_entry_reflect records arbitrary failed VM-entry reasons/quals while
    // nvmx_failed_entry_finish stays strict
    {
        struct nvmx st{};
        assert(nvmx_init(&st, 0x1000ull, 0x2000ull, 48u));
        st.root = true;
        st.prepared = true;
        st.current = 0x2000ull;
        assert(!nvmx_failed_entry_finish(&st, 0x80000022ull, 0x1234ull));
        assert(nvmx_failed_entry_reflect(&st, 0x80000022ull, 0x1234ull));
        uint64_t r = 0u, q = 0u;
        assert(nvmx_peek(&st, 0x4402u, &r) && r == 0x80000022ull);
        assert(nvmx_peek(&st, 0x6400u, &q) && q == 0x1234ull);
        assert(!st.prepared);
    }

    // v17 regression: IA32_SYSENTER_CS/ESP/EIP (0x174/0x175/0x176) MSR set/get support
    {
        syle::vmx::backend::cpu_state msr_cpu{};
        uint64_t val = 0u;
        assert(syle::vmx::backend::cpu_set_msr(msr_cpu, 0x174u, 0x12340010ull) == syle::hv_status::ok);
        assert(syle::vmx::backend::cpu_set_msr(msr_cpu, 0x175u, 0xffff800010001000ull) == syle::hv_status::ok);
        assert(syle::vmx::backend::cpu_set_msr(msr_cpu, 0x176u, 0xffff800020002000ull) == syle::hv_status::ok);
        assert(syle::vmx::backend::cpu_get_msr(msr_cpu, 0x174u, val) == syle::hv_status::ok && val == 0x12340010ull);
        assert(syle::vmx::backend::cpu_get_msr(msr_cpu, 0x175u, val) == syle::hv_status::ok &&
               val == 0xffff800010001000ull);
        assert(syle::vmx::backend::cpu_get_msr(msr_cpu, 0x176u, val) == syle::hv_status::ok &&
               val == 0xffff800020002000ull);
        syle::hv_sregs msr_sregs{};
        assert(syle::vmx::backend::cpu_get_sregs(msr_cpu, msr_sregs) == syle::hv_status::ok);
        assert(msr_sregs.sysenter_cs == 0x12340010u);
    }

    // v18 regression: nested_ept_sparse_init/destroy flush-failure retention & retry
    {
        struct sparse_test_ctx {
                bool allow_flush{false};
                int allocs{0};
                int frees{0};
                alignas(4096) uint8_t pages[4][4096]{};
        } sctx;
        struct nested_sparse_ops sops{};
        sops.alloc = [](void *c, struct nested_sparse_page *pg) noexcept -> bool {
            auto *x = static_cast<sparse_test_ctx *>(c);
            if (x->allocs >= 4)
                return false;
            pg->view = x->pages[x->allocs];
            pg->hpa = 0x100000ull + static_cast<uint64_t>(x->allocs) * 4096ull;
            ++x->allocs;
            return true;
        };
        sops.free = [](void *c, struct nested_sparse_page) noexcept -> bool {
            ++static_cast<sparse_test_ctx *>(c)->frees;
            return true;
        };
        sops.flush = [](void *c, uint64_t) noexcept -> bool {
            return static_cast<sparse_test_ctx *>(c)->allow_flush;
        };
        struct nested_ept_sparse tree{};
        assert(!nested_ept_sparse_init(&tree, &sops, &sctx, 48u));
        assert(tree.root != nullptr);
        assert(!nested_ept_sparse_destroy(&tree));
        assert(sctx.frees == 0);
        sctx.allow_flush = true;
        assert(nested_ept_sparse_destroy(&tree));
        assert(sctx.frees == sctx.allocs);
    }

    // v26 regression: pure C++20 svm::nested_engine software semantics
    {
        syle::svm::nested_engine eng{};
        assert(!eng.init(35u));
        assert(eng.init(48u));
        assert(eng.ready() && eng.gif() && !eng.quiesced() && !eng.released());
        assert(syle::svm::nested_engine::is_msr_supported(SYLE_SVM_MSR_VM_CR));
        assert(syle::svm::nested_engine::is_msr_supported(SYLE_SVM_MSR_VM_HSAVE_PA));
        assert(!syle::svm::nested_engine::is_msr_supported(0x1234u));
        assert(eng.handle_virt_exit(0u, SYLE_SVM_EXIT_CLGI, 0u, 3u, 0u, 0u) == syle::svm::nested_status::cont);
        assert(!eng.gif());
        assert(eng.handle_virt_exit(0u, SYLE_SVM_EXIT_STGI, 0u, 3u, 0u, 0u) == syle::svm::nested_status::cont);
        assert(eng.gif());
        uint64_t val = 0x200000ull;
        assert(eng.handle_virt_msr(0u, SYLE_SVM_MSR_VM_HSAVE_PA, true, val) == syle::svm::nested_status::cont);
        val = 0u;
        assert(eng.handle_virt_msr(0u, SYLE_SVM_MSR_VM_HSAVE_PA, false, val) == syle::svm::nested_status::cont &&
               val == 0x200000ull);
        val = (UINT64_C(1) << 3) | (UINT64_C(1) << 4);
        assert(eng.handle_virt_msr(0u, SYLE_SVM_MSR_VM_CR, true, val) == syle::svm::nested_status::cont);
        assert(eng.quiesce() && eng.quiesced());
        assert(eng.release() && eng.released());

        syle::svm::nested_engine eng_fault{};
        assert(eng_fault.init(48u));
        val = 0x1001ull;
        assert(eng_fault.handle_virt_msr(0u, SYLE_SVM_MSR_VM_HSAVE_PA, true, val) == syle::svm::nested_status::fault);
        assert(eng_fault.failed() && !eng_fault.init(48u));
    }

    // v26 regression: VMX EPT missing GPA/GLA fail-closed & kHvExitValidVmentryRejected distinction
    {
        vmx_session sess{};
        test_vmx_pcpu_hw hw{};
        vmx_ops ops{};
        sess.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release, test_vmx_pcpu_hw::mem_map,
                       test_vmx_pcpu_hw::mem_wb};
        ops.physical_bits = 48u;
        ops.intel_vmx = true;
        ops.capture = test_vmx_pcpu_hw::capture;
        ops.read_msr = test_vmx_pcpu_hw::read_msr;
        ops.vmxon = test_vmx_pcpu_hw::vmxon;
        ops.vmclear = test_vmx_pcpu_hw::vmclear;
        ops.vmptrld = test_vmx_pcpu_hw::vmptrld;
        ops.vmwrite = test_vmx_pcpu_hw::vmwrite;
        ops.invept = test_vmx_pcpu_hw::invept;
        ops.vmxoff = test_vmx_pcpu_hw::vmxoff;
        ops.context = &hw;

        struct ept_contract_ctx {
                bool enter_ok{true};
                uint64_t exit_reason{48u};
                uint64_t exit_qual{0x81u};
                bool allow_gpa{false};
                bool allow_gla{false};
        } ectx{};

        syle::vmx::backend::pcpu_transport tr{};
        tr.session = &sess;
        sess.ops = ops;
        tr.run_ctx = &ectx;
        tr.enter = [](void *c) noexcept -> bool {
            return static_cast<ept_contract_ctx *>(c)->enter_ok;
        };
        tr.vmread = [](void *c, uint32_t fld, uint64_t *out) noexcept -> bool {
            const auto &x = *static_cast<const ept_contract_ctx *>(c);
            if (fld == 0x4402u) {
                *out = x.exit_reason;
                return true;
            }
            if (fld == 0x6400u) {
                *out = x.exit_qual;
                return true;
            }
            if (fld == 0x440cu) {
                *out = 3u;
                return true;
            }
            if (fld == 0x2400u) {
                if (!x.allow_gpa)
                    return false;
                *out = 0x500000ull;
                return true;
            }
            if (fld == 0x640au) {
                if (!x.allow_gla)
                    return false;
                *out = 0xffff800000005000ull;
                return true;
            }
            *out = 0u;
            return true;
        };
        assert(syle::vmx::backend::register_pcpu(0u, tr) == syle::hv_status::ok);

        struct pool_v26 {
                alignas(4096) uint8_t pages[8][4096]{};
                uint32_t allocs{};
        } p26{};

        syle::host_ops hops{};
        hops.pages.ctx = &p26;
        hops.pages.alloc_page = [](void *c, uint64_t &hpa, void *&va) noexcept -> bool {
            auto &pp = *static_cast<pool_v26 *>(c);
            if (pp.allocs >= 8u)
                return false;
            hpa = 0x900000ull + static_cast<uint64_t>(pp.allocs) * 4096ull;
            va = pp.pages[pp.allocs++];
            return true;
        };
        hops.pages.free_page = [](void *, uint64_t, void *) noexcept {};
        hops.pages.try_free_page = [](void *, uint64_t, void *) noexcept -> bool {
            return true;
        };
        hops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool {
            return true;
        };

        syle::hv hv26{};
        assert(hv26.init_backend<vmx_stage2_test_backend>(hops) == syle::hv_status::ok);
        assert(hv26.enable_on_cpu(0u) == syle::hv_status::ok);
        syle::test::memory_fixture mem26{};
        assert(mem26.init(hv26, 99u) == syle::hv_status::ok);
        syle::test::cpu_fixture cpu26{};
        assert(cpu26.make(hv26, 0u, mem26) == syle::hv_status::ok);
        assert(cpu26->bind_pcpu(0u) == syle::hv_status::ok);

        // 1. EPT violation missing GPA -> hw_fault, NOT vmentry_rejected
        syle::hv_exit ex{};
        assert(cpu26->run(ex) == syle::hv_status::hw_fault);
        assert((ex.valid_fields & syle::kHvExitValidVmentryRejected) == 0u);

        // 2. EPT violation with qual bit 7 set but missing GLA -> hw_fault, NOT vmentry_rejected
        ectx.allow_gpa = true;
        ex = {};
        assert(cpu26->run(ex) == syle::hv_status::hw_fault);
        assert((ex.valid_fields & syle::kHvExitValidVmentryRejected) == 0u);

        // 3. EPT violation with both GPA & GLA -> ok with both valid bits set
        ectx.allow_gla = true;
        ex = {};
        assert(cpu26->run(ex) == syle::hv_status::ok);
        assert((ex.valid_fields & syle::kHvExitValidGuestPhys) != 0u);
        assert((ex.valid_fields & syle::kHvExitValidGuestLinear) != 0u);

        // 4. Direct VM-entry rejection (!entered) -> hw_fault WITH kHvExitValidVmentryRejected
        ectx.enter_ok = false;
        ex = {};
        assert(cpu26->run(ex) == syle::hv_status::hw_fault);
        assert((ex.valid_fields & syle::kHvExitValidVmentryRejected) != 0u);

        assert(cpu26->unbind_pcpu() == syle::hv_status::ok);
        assert(cpu26.destroy(mem26) == syle::hv_status::ok);
        assert(mem26.destroy(hv26) == syle::hv_status::ok);
        assert(hv26.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(hv26.shutdown_backend() == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
    }

    // 27. x2APIC 0x809 (APR) is never aliased to VMX TPR threshold; EFER validates reserved bits & preserves LMA.
    {
        syle::vmx::vp vmx_unit{};
        assert(vmx_unit.init(0u, UINT64_C(0x1000)) == syle::hv_status::ok);
        assert(vmx_unit.set_msr(0x809u, 4u) == syle::hv_status::unsupported);
        assert(vmx_unit.set_tpr_threshold(4u) == syle::hv_status::unsupported);
        assert(vmx_unit.set_msr(0xc0000080u, UINT64_C(1) << 20) == syle::hv_status::invalid_arg);
        assert(vmx_unit.set_msr(0xc0000080u, UINT64_C(0x501)) == syle::hv_status::ok);
        uint64_t efer_rb = 0u;
        assert(vmx_unit.get_msr(0xc0000080u, efer_rb) == syle::hv_status::ok && efer_rb == UINT64_C(0x101));
        assert(vmx_unit.destroy() == syle::hv_status::ok);
    }

    // 28. Stage-2 generation tracking, quarantine rejection, and per-pCPU INVEPT in enter_once/migrate.
    {
        test_vmx_pcpu_hw hw0{}, hw1{};
        test_ept_page_pool ept_pool{};
        vmx_session sess0{}, sess1{};
        auto init_sess = [](vmx_session &sess, test_vmx_pcpu_hw &hw) {
            vmx_ops ops_out{};
            ops_out.context = &hw;
            ops_out.physical_bits = 48u;
            ops_out.intel_vmx = true;
            ops_out.capture = test_vmx_pcpu_hw::capture;
            ops_out.read_msr = [](void *ctx, uint32_t msr, uint64_t *out) noexcept -> bool {
                if (msr == 0x48cu) {
                    *out = (1ull << 20) | (1ull << 25);
                    return true;
                }
                return test_vmx_pcpu_hw::read_msr(ctx, msr, out);
            };
            ops_out.vmxon = test_vmx_pcpu_hw::vmxon;
            ops_out.vmclear = test_vmx_pcpu_hw::vmclear;
            ops_out.vmptrld = test_vmx_pcpu_hw::vmptrld;
            ops_out.vmwrite = test_vmx_pcpu_hw::vmwrite;
            ops_out.invept = test_vmx_pcpu_hw::invept;
            ops_out.vmxoff = test_vmx_pcpu_hw::vmxoff;
            sess.ops = ops_out;
            sess.host.cs = 0x08u;
            sess.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release,
                           test_vmx_pcpu_hw::mem_map, test_vmx_pcpu_hw::mem_wb};
        };
        init_sess(sess0, hw0);
        init_sess(sess1, hw1);

        uint32_t active_pcpu = 0u;
        uint32_t online_pcpus = 1u;
        auto cur_vmcs0 = +[](void *raw) noexcept -> uint64_t {
            return static_cast<test_vmx_pcpu_hw *>(raw)->current_vmcs;
        };
        syle::vmx::backend::pcpu_transport t0{
            &sess0, &hw0, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter,
        };
        t0.current_vmcs = cur_vmcs0;
        syle::vmx::backend::pcpu_transport t1{
            &sess1, &hw1, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter,
        };
        t1.current_vmcs = cur_vmcs0;
        assert(syle::vmx::backend::register_pcpu(0u, t0) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(1u, t1) == syle::hv_status::ok);

        struct smp28_ctx {
            test_ept_page_pool *pool{};
            uint32_t *cur{};
            uint32_t *online{};
        } smp28{&ept_pool, &active_pcpu, &online_pcpus};
        syle::host_ops ops{};
        ops.pages = {&ept_pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.ctx = &smp28;
        ops.smp.current_pcpu = [](void *raw) noexcept -> uint32_t {
            return *static_cast<smp28_ctx *>(raw)->cur;
        };
        ops.smp.pcpu_count = [](void *raw) noexcept -> uint32_t {
            return *static_cast<smp28_ctx *>(raw)->online;
        };
        ops.smp.broadcast_invept = [](void *raw, uint16_t sid, uint64_t eptp) noexcept -> bool {
            return test_ept_page_pool::broadcast_invept(static_cast<smp28_ctx *>(raw)->pool, sid, eptp);
        };
        ops.smp.call_on_pcpu = [](void *raw, uint32_t cpu_id, bool (*fn)(void *) noexcept, void *arg,
                                  uint64_t) noexcept -> syle::smp_call_status {
            auto &sc = *static_cast<smp28_ctx *>(raw);
            const uint32_t prev = *sc.cur;
            *sc.cur = cpu_id;
            const bool ok = fn(arg);
            *sc.cur = prev;
            return ok ? syle::smp_call_status::ok : syle::smp_call_status::failed;
        };

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        active_pcpu = 1u;
        assert(host_hv.enable_on_cpu(1u) == syle::hv_status::ok);
        active_pcpu = 0u;

        syle::test::memory_fixture mem{};
        assert(mem.init(host_hv, 42u) == syle::hv_status::ok);
        const uint64_t gen0 = mem.stage2_generation();
        assert(gen0 >= 1u && !mem.stage2_quarantined());

        syle::test::cpu_fixture cpu{};
        assert(cpu.make(host_hv, 0u, mem) == syle::hv_status::ok);
        assert(cpu->bind_pcpu(0u) == syle::hv_status::ok);

        // First map increments generation; failed broadcast_invept leaves EPT unready and blocks run & migrate_pcpu.
        assert(mem.map(0x2000u, 0x402000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        const uint64_t gen1 = mem.stage2_generation();
        assert(gen1 > gen0);

        ept_pool.fail_invept = true;
        assert(mem.flush() == syle::hv_status::hw_fault);

        syle::hv_exit ex{};
        const uint32_t enters0 = hw0.enter_calls;
        assert(cpu->run(ex) == syle::hv_status::invalid_state);
        assert(hw0.enter_calls == enters0);
        assert(cpu->migrate_pcpu(1u) == syle::hv_status::invalid_state);
        assert(cpu->bound_pcpu() == 0);

        // Retry broadcast flush succeeds while only pCPU 0 is counted online -> pCPU 0 is synced (no extra INVEPT),
        // while pCPU 1 remains at synced_generation == 0 < gen1.
        ept_pool.fail_invept = false;
        assert(mem.flush() == syle::hv_status::ok);

        const uint32_t invept0_before = hw0.invept_calls;
        assert(cpu->run(ex) == syle::hv_status::ok);
        assert(hw0.invept_calls == invept0_before);
        assert(hw0.enter_calls == enters0 + 1u);

        // Second vCPU bound to lagging pCPU 1: if local INVEPT fails on pCPU 1, enter_once must refuse entry.
        syle::test::cpu_fixture cpu1{};
        assert(cpu1.make(host_hv, 1u, mem) == syle::hv_status::ok);
        active_pcpu = 1u;
        assert(cpu1->bind_pcpu(1u) == syle::hv_status::ok);
        sess1.ops.invept = [](void *, uint64_t) noexcept { return false; };
        const uint32_t enters1_before = hw1.enter_calls;
        assert(cpu1->run(ex) == syle::hv_status::hw_fault);
        assert(hw1.enter_calls == enters1_before);

        // Restoring local INVEPT on lagging pCPU 1 allows enter_once to sync and enter; subsequent run does not repeat.
        sess1.ops.invept = test_vmx_pcpu_hw::invept;
        const uint32_t invept1_before = hw1.invept_calls;
        assert(cpu1->run(ex) == syle::hv_status::ok);
        assert(hw1.invept_calls == invept1_before + 1u);
        assert(hw1.enter_calls == enters1_before + 1u);
        assert(cpu1->run(ex) == syle::hv_status::ok);
        assert(hw1.invept_calls == invept1_before + 1u);
        assert(hw1.enter_calls == enters1_before + 2u);
        assert(cpu1.destroy(mem) == syle::hv_status::ok);
        active_pcpu = 0u;

        // Protect increments generation; flush covers pCPU 0; migrate_pcpu(1u) runs local INVEPT on pCPU 1 and syncs it.
        assert(mem.protect(0x2000u, 0x1000u, {1, 0, 0, syle::mem_cache_type::wb}) == syle::hv_status::ok);
        const uint64_t gen2 = mem.stage2_generation();
        assert(gen2 > gen1);
        assert(mem.flush() == syle::hv_status::ok);

        hw1.field_count = hw0.field_count;
        std::memcpy(hw1.field_ids, hw0.field_ids, sizeof(hw0.field_ids));
        std::memcpy(hw1.field_vals, hw0.field_vals, sizeof(hw0.field_vals));
        const uint32_t invept1_mig = hw1.invept_calls;
        assert(cpu->migrate_pcpu(1u) == syle::hv_status::ok);
        assert(cpu->bound_pcpu() == 1);
        assert(hw1.invept_calls == invept1_mig + 1u);
        active_pcpu = 1u;
        assert(cpu->run(ex) == syle::hv_status::ok);
        assert(hw1.invept_calls == invept1_mig + 1u);
        assert(hw1.enter_calls == enters1_before + 3u);

        active_pcpu = 0u;
        assert(cpu.destroy(mem) == syle::hv_status::ok);
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        active_pcpu = 1u;
        assert(host_hv.disable_on_cpu(1u) == syle::hv_status::ok);
        active_pcpu = 0u;
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(host_hv.shutdown_backend() == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(1u) == syle::hv_status::ok);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
    }

    // 29. Fail-closed destructor guards: drained destruction succeeds; undrained traps (SIGILL/SIGTRAP).
    {
        auto expect_trap = [](auto &&fn) {
            std::fflush(nullptr);
            const pid_t pid = ::fork();
            assert(pid >= 0);
            if (pid == 0) {
                fn();
                ::_exit(0);
            }
            int st = 0;
            assert(::waitpid(pid, &st, 0) == pid);
            assert(WIFSIGNALED(st) && (WTERMSIG(st) == SIGILL || WTERMSIG(st) == SIGTRAP));
        };

        // 29a. syle::vp: clean default destruction succeeds; pending I/O traps.
        {
            syle::vp clean_vp{};
            assert(!clean_vp.io_pending());
        }
        expect_trap([] {
            struct dirty_vp final : syle::vp {
                syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override {
                    out = {};
                    return syle::hv_status::ok;
                }
                syle::hv_status set_regs(const syle::hv_gprs &) noexcept override { return syle::hv_status::ok; }
                void stage_pending() {
                    syle::hv_exit ex{};
                    ex.reason = syle::exit_reason::io;
                    ex.insn_len = 1u;
                    ex.qual = (UINT64_C(0x3f8) << 16) | 8u;  // 1-byte IN
                    pio_ops ops{};
                    ops.ctx = this;
                    ops.read = [](void *c, syle::hv_gprs &g) noexcept {
                        return static_cast<dirty_vp *>(c)->get_regs(g);
                    };
                    ops.commit = [](void *c, const syle::hv_gprs &g) noexcept {
                        return static_cast<dirty_vp *>(c)->set_regs(g);
                    };
                    assert(prepare_pio(ex, false, pio_source::serial, ops) == syle::hv_status::ok);
                    assert(io_pending());
                }
            };
            dirty_vp v{};
            v.stage_pending();
        });

        // 29b. syle::vmx::vp: drained init/destroy succeeds; undrained init traps.
        {
            syle::vmx::vp clean_vmx_vp{};
            assert(clean_vmx_vp.init(0u, UINT64_C(0x1000)) == syle::hv_status::ok);
            assert(clean_vmx_vp.destroy() == syle::hv_status::ok);
        }
        expect_trap([] {
            syle::vmx::vp dirty_vmx_vp{};
            assert(dirty_vmx_vp.init(0u, UINT64_C(0x1000)) == syle::hv_status::ok);
        });

        // 29c. syle::vmx::session: drained register/unregister succeeds; undrained transport traps.
        {
            syle::vmx::session clean_sess{};
            vmx_session raw_s{};
            syle::vmx::session::transport_ops t{&raw_s};
            assert(clean_sess.register_transport(t) == syle::hv_status::ok);
            assert(clean_sess.unregister_transport() == syle::hv_status::ok);
        }
        expect_trap([] {
            syle::vmx::session dirty_sess{};
            vmx_session raw_s{};
            syle::vmx::session::transport_ops t{&raw_s};
            assert(dirty_sess.register_transport(t) == syle::hv_status::ok);
        });
    }

    // 30. Legacy ept::registry fault-injection: try_free_page failure -> quarantine -> out-of-order retry -> re-init,
    //     plus init() publish()+close() rollback failure retaining quarantined slot without trapping.
    {
        struct reg_alloc_ctx {
            enum : unsigned { kMaxPages = 32u };
            alignas(4096) uint8_t pages[kMaxPages][4096]{};
            bool live[kMaxPages]{};
            bool fail_free[kMaxPages]{};
            bool fail_invept{};
            unsigned alloc_count{};
            unsigned free_ok_count{};
            unsigned free_fail_count{};
            unsigned live_count() const noexcept {
                unsigned n = 0u;
                for (bool v : live)
                    if (v) ++n;
                return n;
            }
        };
        static reg_alloc_ctx rctx{};
        rctx = {};

        syle::host_ops hops{};
        hops.pages.ctx = &rctx;
        hops.pages.alloc_page = [](void *c, uint64_t &pa, void *&va) noexcept -> bool {
            auto &x = *static_cast<reg_alloc_ctx *>(c);
            for (unsigned i = 0u; i < reg_alloc_ctx::kMaxPages; ++i) {
                if (!x.live[i]) {
                    x.live[i] = true;
                    pa = UINT64_C(0x4000000) + static_cast<uint64_t>(i) * 4096ull;
                    va = x.pages[i];
                    ++x.alloc_count;
                    return true;
                }
            }
            return false;
        };
        hops.pages.try_free_page = [](void *c, uint64_t pa, void *va) noexcept -> bool {
            auto &x = *static_cast<reg_alloc_ctx *>(c);
            assert(pa >= UINT64_C(0x4000000));
            const uint64_t idx = (pa - UINT64_C(0x4000000)) / 4096ull;
            assert(idx < reg_alloc_ctx::kMaxPages && va == x.pages[idx]);
            // Must never double-free an already-freed page.
            assert(x.live[idx]);
            if (x.fail_free[idx]) {
                ++x.free_fail_count;
                return false;
            }
            x.live[idx] = false;
            ++x.free_ok_count;
            return true;
        };
        hops.smp.ctx = &rctx;
        hops.smp.broadcast_invept = [](void *c, uint16_t, uint64_t) noexcept -> bool {
            return !static_cast<reg_alloc_ctx *>(c)->fail_invept;
        };

        syle::hv_caps caps{};
        caps.phys_addr_bits = 48u;

        // 30a. Partial try_free_page failure during destroy() retains quarantined slot, rejects map/unmap,
        //      retries cleanly with zero double-frees, and recovers slot for re-init.
        uint64_t root_pa = 0u, root_token = 0u;
        assert(syle::vmx::ept::registry::init(hops, caps, 1u, root_pa, root_token) == syle::hv_status::ok);
        assert(root_pa != 0u && root_token != 0u);
        const syle::mem_perm rwx{1, 1, 1};
        assert(syle::vmx::ept::registry::map(root_pa, UINT64_C(0x1000), UINT64_C(0x5000000), 4096u,
                                             rwx) == syle::hv_status::ok);
        assert(rctx.live_count() == 4u);  // PML4 + PDPT + PD + PT

        // Fail freeing pages 0 and 2 on first destroy().
        rctx.fail_free[0] = true;
        rctx.fail_free[2] = true;
        assert(syle::vmx::ept::registry::destroy(root_pa) == syle::hv_status::hw_fault);
        assert(rctx.live_count() == 2u && rctx.live[0] && !rctx.live[1] && rctx.live[2] && !rctx.live[3]);

        // Quarantined slot must reject map and unmap.
        assert(syle::vmx::ept::registry::map(root_pa, UINT64_C(0x2000), UINT64_C(0x5001000), 4096u,
                                             rwx) == syle::hv_status::invalid_arg);
        assert(syle::vmx::ept::registry::unmap(root_pa, UINT64_C(0x1000), 4096u) == syle::hv_status::invalid_arg);

        // Out-of-order retry: unblock page 2 first, then page 0.
        rctx.fail_free[2] = false;
        assert(syle::vmx::ept::registry::destroy(root_pa) == syle::hv_status::hw_fault);
        assert(rctx.live_count() == 1u && rctx.live[0] && !rctx.live[2]);

        rctx.fail_free[0] = false;
        assert(syle::vmx::ept::registry::destroy(root_pa) == syle::hv_status::ok);
        assert(rctx.live_count() == 0u);

        // Re-init after recovery succeeds.
        uint64_t root_pa2 = 0u, root_token2 = 0u;
        assert(syle::vmx::ept::registry::init(hops, caps, 2u, root_pa2, root_token2) == syle::hv_status::ok);
        assert(syle::vmx::ept::registry::destroy(root_pa2) == syle::hv_status::ok);
        assert(rctx.live_count() == 0u);

        // 30b. destroy() with invept failure followed by try_free_page failure retains quarantined slot,
        //      and subsequent destroy() retry after both clear frees the root page and recovers the slot.
        uint64_t q_pa = 0u, q_token = 0u;
        assert(syle::vmx::ept::registry::init(hops, caps, 3u, q_pa, q_token) == syle::hv_status::ok);
        assert(rctx.live_count() == 1u && rctx.live[0]);
        rctx.fail_invept = true;
        rctx.fail_free[0] = true;
        assert(syle::vmx::ept::registry::destroy(q_pa) == syle::hv_status::hw_fault);
        assert(rctx.live_count() == 1u && rctx.live[0]);
        // Unblock invept while free still fails -> stays quarantined.
        rctx.fail_invept = false;
        assert(syle::vmx::ept::registry::destroy(q_pa) == syle::hv_status::hw_fault);
        assert(rctx.live_count() == 1u && rctx.live[0]);
        // Unblock free -> destroy recovers slot cleanly.
        rctx.fail_free[0] = false;
        assert(syle::vmx::ept::registry::destroy(q_pa) == syle::hv_status::ok);
        assert(rctx.live_count() == 0u);

        // 30c. init() failure (allocated page exceeds caps.phys_addr_bits) with clean rollback:
        //      returns no_memory, root_pa == 0, root_token == 0, no slot or page retained.
        struct init_fail_ctx {
            alignas(4096) uint8_t page[4096]{};
            uint64_t next_hpa{UINT64_C(1) << 36};
            bool live{};
            bool fail_free{};
            unsigned free_ok{};
            unsigned free_fail{};
        } ifctx{};
        syle::host_ops ifops{};
        ifops.pages.ctx = &ifctx;
        ifops.pages.alloc_page = [](void *c, uint64_t &pa, void *&va) noexcept -> bool {
            auto &x = *static_cast<init_fail_ctx *>(c);
            if (x.live)
                return false;
            x.live = true;
            pa = x.next_hpa;
            va = x.page;
            return true;
        };
        ifops.pages.try_free_page = [](void *c, uint64_t pa, void *va) noexcept -> bool {
            auto &x = *static_cast<init_fail_ctx *>(c);
            assert(x.live && pa == x.next_hpa && va == x.page);
            if (x.fail_free) {
                ++x.free_fail;
                return false;
            }
            x.live = false;
            ++x.free_ok;
            return true;
        };
        ifops.smp.ctx = &ifctx;
        ifops.smp.broadcast_invept = [](void *, uint16_t, uint64_t) noexcept -> bool { return true; };

        syle::hv_caps caps36{};
        caps36.phys_addr_bits = 36u;
        uint64_t if_pa = UINT64_C(0xdead), if_tok = UINT64_C(0xbeef);
        assert(syle::vmx::ept::registry::init(ifops, caps36, 4u, if_pa, if_tok) == syle::hv_status::no_memory);
        assert(if_pa == 0u && if_tok == 0u && !ifctx.live && ifctx.free_ok == 1u);

        // 30d. init() failure with try_free_page failure: quarantines slot and returns stable recovery
        //      credential root_pa != 0 (root_token == 0); rejects map/unmap/protect/flush;
        //      destroy(root_pa) retries cleanly and recovers the slot for full-capacity reuse.
        ifctx.fail_free = true;
        assert(syle::vmx::ept::registry::init(ifops, caps36, 5u, if_pa, if_tok) == syle::hv_status::hw_fault);
        assert(if_pa == ifctx.next_hpa && if_tok == 0u && ifctx.live && ifctx.free_fail == 1u);
        assert(syle::vmx::ept::registry::map(if_pa, UINT64_C(0x1000), UINT64_C(0x2000), 4096u, rwx) ==
               syle::hv_status::invalid_arg);
        assert(syle::vmx::ept::registry::unmap(if_pa, UINT64_C(0x1000), 4096u) == syle::hv_status::invalid_arg);
        assert(syle::vmx::ept::registry::protect(if_pa, UINT64_C(0x1000), 4096u, rwx) ==
               syle::hv_status::invalid_arg);
        assert(syle::vmx::ept::registry::flush(5u, 0u) == syle::hv_status::invalid_arg);
        // Retry destroy while free still fails -> remains quarantined.
        assert(syle::vmx::ept::registry::destroy(if_pa) == syle::hv_status::hw_fault);
        assert(ifctx.live && ifctx.free_fail == 2u);
        // Unblock free -> destroy completes and releases slot cleanly.
        ifctx.fail_free = false;
        assert(syle::vmx::ept::registry::destroy(if_pa) == syle::hv_status::ok);
        assert(!ifctx.live && ifctx.free_ok == 2u);
        // Subsequent destroy on recovered handle is rejected.
        assert(syle::vmx::ept::registry::destroy(if_pa) == syle::hv_status::invalid_arg);
        // Re-init with valid physical address succeeds using recovered slot.
        ifctx.next_hpa = UINT64_C(0x6000000);
        assert(syle::vmx::ept::registry::init(ifops, caps36, 6u, if_pa, if_tok) == syle::hv_status::ok);
        assert(if_pa == UINT64_C(0x6000000) && if_tok != 0u && ifctx.live);
        assert(syle::vmx::ept::registry::destroy(if_pa) == syle::hv_status::ok);
        assert(!ifctx.live);

        // 30e. domain::slat::init() propagates init-failure quarantine credential from ept::registry,
        //      rejects operations while quarantined, and drains via domain::slat::destroy().
        {
            struct vmx_slat_if_backend : syle::vmx::backend {
                static syle::hv_status probe(syle::hv_caps &out) noexcept {
                    out = {};
                    out.vendor = syle::hv_vendor::intel_vmx;
                    out.phys_addr_bits = 36u;
                    return syle::hv_status::ok;
                }
            };
            ifctx.next_hpa = UINT64_C(1) << 36;
            ifctx.fail_free = true;
            syle::hv slat_host{};
            assert(slat_host.init_backend<vmx_slat_if_backend>(ifops) == syle::hv_status::ok);
            syle::test::memory_fixture mem{};
            assert(mem.init(slat_host, 7u) == syle::hv_status::hw_fault);
            assert(mem.stage2_quarantined() && !mem.valid() && !mem.closed());
            assert(mem.root_pa() == ifctx.next_hpa && mem.root_token() == 0u);
            assert(slat_host.active_mems() == 1u && ifctx.live);
            assert(mem.init(slat_host, 7u) == syle::hv_status::invalid_state);
            assert(mem.map(UINT64_C(0x1000), UINT64_C(0x2000), 4096u, rwx) == syle::hv_status::invalid_state);
            assert(mem.unmap(UINT64_C(0x1000), 4096u) == syle::hv_status::invalid_state);
            assert(mem.protect(UINT64_C(0x1000), 4096u, rwx) == syle::hv_status::invalid_state);
            assert(mem.flush() == syle::hv_status::invalid_state);
            // Retry destroy while free still fails -> stays quarantined.
            assert(mem.destroy(slat_host) == syle::hv_status::hw_fault);
            assert(mem.stage2_quarantined() && !mem.closed() && slat_host.active_mems() == 1u);
            // Unblock free -> destroy drains quarantined slot and releases host stage2 reservation.
            ifctx.fail_free = false;
            assert(mem.destroy(slat_host) == syle::hv_status::ok);
            assert(!mem.stage2_quarantined() && mem.closed() && slat_host.active_mems() == 0u && !ifctx.live);
            // Re-init with valid HPA succeeds.
            ifctx.next_hpa = UINT64_C(0x6000000);
            assert(mem.init(slat_host, 8u) == syle::hv_status::ok);
            assert(mem.valid() && mem.destroy(slat_host) == syle::hv_status::ok && !ifctx.live);
            assert(slat_host.shutdown_backend() == syle::hv_status::ok);
        }
    }

    // 31. nested_ept_sparse fault-injection: bool ops.free failure retains unfreed nodes/leaves/orphan pages
    //     with poisoned=true, nested_ept_sparse_init_mode rejects active/poisoned/retaining trees,
    //     and destroy retries cleanly with zero double-free.
    {
        struct sparse_fi_ctx {
            enum : unsigned { kMaxPages = 16u };
            alignas(4096) uint8_t pages[kMaxPages][4096]{};
            bool live[kMaxPages]{};
            bool fail_free[kMaxPages]{};
            unsigned fail_alloc_after{kMaxPages};
            unsigned alloc_calls{};
            bool bad_hpa_on_next_alloc{};
            uint64_t bad_hpa_value{UINT64_C(1) << 48};
            unsigned bad_hpa_slot{kMaxPages};
            unsigned live_count() const noexcept {
                unsigned n = 0u;
                for (bool v : live)
                    if (v) ++n;
                return n;
            }
        } fctx{};

        struct nested_sparse_ops fops{};
        fops.alloc = [](void *c, struct nested_sparse_page *pg) noexcept -> bool {
            auto &x = *static_cast<sparse_fi_ctx *>(c);
            if (x.alloc_calls >= x.fail_alloc_after)
                return false;
            for (unsigned i = 0u; i < sparse_fi_ctx::kMaxPages; ++i) {
                if (!x.live[i]) {
                    x.live[i] = true;
                    ++x.alloc_calls;
                    pg->view = x.pages[i];
                    if (x.bad_hpa_on_next_alloc) {
                        x.bad_hpa_on_next_alloc = false;
                        x.bad_hpa_slot = i;
                        pg->hpa = x.bad_hpa_value;
                    } else {
                        pg->hpa = UINT64_C(0x200000) + static_cast<uint64_t>(i) * 4096ull;
                    }
                    return true;
                }
            }
            return false;
        };
        fops.free = [](void *c, struct nested_sparse_page pg) noexcept -> bool {
            auto &x = *static_cast<sparse_fi_ctx *>(c);
            uint64_t idx = sparse_fi_ctx::kMaxPages;
            if (x.bad_hpa_slot < sparse_fi_ctx::kMaxPages && pg.hpa == x.bad_hpa_value) {
                idx = x.bad_hpa_slot;
            } else {
                assert(pg.hpa >= UINT64_C(0x200000));
                idx = (pg.hpa - UINT64_C(0x200000)) / 4096ull;
            }
            assert(idx < sparse_fi_ctx::kMaxPages && pg.view == x.pages[idx]);
            // Must never double-free an already-freed page.
            assert(x.live[idx]);
            if (x.fail_free[idx])
                return false;
            x.live[idx] = false;
            if (idx == x.bad_hpa_slot)
                x.bad_hpa_slot = sparse_fi_ctx::kMaxPages;
            return true;
        };
        fops.flush = [](void *, uint64_t) noexcept -> bool { return true; };

        struct nested_ept_sparse tree{};
        assert(nested_ept_sparse_init(&tree, &fops, &fctx, 48u));
        assert(fctx.live_count() == 2u);

        // Active tree cannot be overwritten by nested_ept_sparse_init_mode.
        assert(!nested_ept_sparse_init_mode(&tree, &fops, &fctx, 48u, false));

        struct nested_ept_result res{};
        res.status = NESTED_EPT_OK;
        res.leaf_resolved = true;
        res.l1_gpa = UINT64_C(0x1000);
        res.hpa = UINT64_C(0x800000);
        res.effective12 = 7u;
        res.effective02 = 7u;
        assert(nested_ept_sparse_fill(&tree, UINT64_C(0x1000), &res) == NESTED_SPARSE_OK);
        const unsigned filled_live = fctx.live_count();
        assert(filled_live > 2u);

        // 31a. Fail free on leaf page (last allocated) during reset -> poisons tree, rejects init_mode.
        fctx.fail_free[filled_live - 1u] = true;
        assert(!nested_ept_sparse_reset(&tree));
        assert(tree.poisoned);
        assert(!nested_ept_sparse_init_mode(&tree, &fops, &fctx, 48u, false));

        // 31b. Also fail free on root table (page 0) during destroy -> retains remaining pages.
        fctx.fail_free[0] = true;
        assert(!nested_ept_sparse_destroy(&tree));
        assert(tree.poisoned && fctx.live_count() > 0u);
        assert(!nested_ept_sparse_init_mode(&tree, &fops, &fctx, 48u, false));

        // Unblock leaf first, then root -> retry frees remaining pages with zero double-free.
        fctx.fail_free[filled_live - 1u] = false;
        assert(!nested_ept_sparse_destroy(&tree));
        assert(tree.poisoned && fctx.live[0]);

        fctx.fail_free[0] = false;
        assert(nested_ept_sparse_destroy(&tree));
        assert(!tree.poisoned && !tree.root && !tree.nodes && !tree.leaves && tree.retained_count == 0u &&
               fctx.live_count() == 0u);

        // 31c. init() failure when alloc(table) succeeds, alloc(meta) fails with OOM, and rollback
        //      ops.free(table) fails -> tree explicitly owns table in retained_pages, rejects init_mode,
        //      and destroy() retries cleanly until free succeeds.
        fctx.alloc_calls = 0u;
        fctx.fail_alloc_after = 1u;  // table succeeds (slot 0), meta fails
        fctx.fail_free[0] = true;
        assert(!nested_ept_sparse_init(&tree, &fops, &fctx, 48u));
        assert(tree.poisoned && !tree.root && !tree.nodes && !tree.leaves && tree.retained_count == 1u);
        assert(fctx.live_count() == 1u && fctx.live[0]);
        assert(!nested_ept_sparse_init_mode(&tree, &fops, &fctx, 48u, false));
        assert(!nested_ept_sparse_destroy(&tree));
        assert(tree.poisoned && tree.retained_count == 1u && fctx.live[0]);
        fctx.fail_free[0] = false;
        assert(nested_ept_sparse_destroy(&tree));
        assert(!tree.poisoned && tree.retained_count == 0u && fctx.live_count() == 0u);

        // 31d. init() failure when alloc(table) succeeds, alloc(meta) returns an invalid HPA, and
        //      ops.free fails on BOTH meta and table -> both retained, out-of-order retry drains both.
        fctx.alloc_calls = 0u;
        fctx.fail_alloc_after = sparse_fi_ctx::kMaxPages;
        fctx.fail_free[0] = true;
        fctx.fail_free[1] = true;
        // First alloc succeeds validly (slot 0), second alloc returns bad HPA (slot 1):
        // set bad_hpa_on_next_alloc via a wrapper or by failing after 1 valid page.
        struct two_orphan_ctx {
            sparse_fi_ctx *inner;
            unsigned step{};
        } octx{&fctx, 0u};
        struct nested_sparse_ops oops = fops;
        oops.alloc = [](void *c, struct nested_sparse_page *pg) noexcept -> bool {
            auto &o = *static_cast<two_orphan_ctx *>(c);
            if (o.step == 1u)
                o.inner->bad_hpa_on_next_alloc = true;
            ++o.step;
            return o.inner->live_count() < sparse_fi_ctx::kMaxPages &&
                   ([&]() noexcept {
                       for (unsigned i = 0u; i < sparse_fi_ctx::kMaxPages; ++i) {
                           if (!o.inner->live[i]) {
                               o.inner->live[i] = true;
                               pg->view = o.inner->pages[i];
                               if (o.inner->bad_hpa_on_next_alloc) {
                                   o.inner->bad_hpa_on_next_alloc = false;
                                   o.inner->bad_hpa_slot = i;
                                   pg->hpa = o.inner->bad_hpa_value;
                               } else {
                                   pg->hpa = UINT64_C(0x200000) + static_cast<uint64_t>(i) * 4096ull;
                               }
                               return true;
                           }
                       }
                       return false;
                   })();
        };
        oops.free = [](void *c, struct nested_sparse_page pg) noexcept -> bool {
            auto &o = *static_cast<two_orphan_ctx *>(c);
            auto &x = *o.inner;
            uint64_t idx = (x.bad_hpa_slot < sparse_fi_ctx::kMaxPages && pg.hpa == x.bad_hpa_value)
                               ? x.bad_hpa_slot
                               : (pg.hpa - UINT64_C(0x200000)) / 4096ull;
            assert(idx < sparse_fi_ctx::kMaxPages && pg.view == x.pages[idx] && x.live[idx]);
            if (x.fail_free[idx])
                return false;
            x.live[idx] = false;
            if (idx == x.bad_hpa_slot)
                x.bad_hpa_slot = sparse_fi_ctx::kMaxPages;
            return true;
        };
        assert(!nested_ept_sparse_init(&tree, &oops, &octx, 48u));
        assert(tree.poisoned && !tree.root && tree.retained_count == 2u && fctx.live_count() == 2u);
        assert(!nested_ept_sparse_init_mode(&tree, &oops, &octx, 48u, false));
        // Out-of-order unblock: free table (slot 0) first while bad meta (slot 1) still fails.
        fctx.fail_free[0] = false;
        assert(!nested_ept_sparse_destroy(&tree));
        assert(tree.poisoned && tree.retained_count == 1u && fctx.live_count() == 1u && !fctx.live[0] && fctx.live[1]);
        // Now unblock bad meta (slot 1).
        fctx.fail_free[1] = false;
        assert(nested_ept_sparse_destroy(&tree));
        assert(!tree.poisoned && tree.retained_count == 0u && fctx.live_count() == 0u);

        // 31e. fill() new_node rollback free failure retains orphan page alongside live root,
        //      and destroy() drains both live tree and retained orphan page cleanly.
        fctx.alloc_calls = 0u;
        fctx.fail_alloc_after = 3u;  // root (2 pages) + 1 table page of child node, then meta fails
        assert(nested_ept_sparse_init(&tree, &fops, &fctx, 48u));
        assert(fctx.live_count() == 2u);
        fctx.fail_free[2] = true;
        assert(nested_ept_sparse_fill(&tree, UINT64_C(0x1000), &res) == NESTED_SPARSE_OOM);
        assert(tree.poisoned && tree.retained_count == 1u && fctx.live_count() == 3u && fctx.live[2]);
        assert(!nested_ept_sparse_destroy(&tree));
        assert(tree.poisoned && !tree.root && !tree.nodes && tree.retained_count == 1u && fctx.live_count() == 1u &&
               fctx.live[2]);
        fctx.fail_free[2] = false;
        assert(nested_ept_sparse_destroy(&tree));
        assert(!tree.poisoned && tree.retained_count == 0u && fctx.live_count() == 0u);

        // Re-init after full destroy succeeds.
        fctx.alloc_calls = 0u;
        fctx.fail_alloc_after = sparse_fi_ctx::kMaxPages;
        assert(nested_ept_sparse_init(&tree, &fops, &fctx, 48u));
        assert(nested_ept_sparse_destroy(&tree) && fctx.live_count() == 0u);
    }

    syle::detail::domain_core_test_access::test_dispatch_tokens();
    std::puts("hv_core_design: PASS");
    return 0;
}
