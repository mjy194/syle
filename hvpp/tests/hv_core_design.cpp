#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/hv.hpp"
#include "../hv/hvdev.hpp"
#include "../hv/svm/svm_backend.hpp"
#include "../hv/vmx/vmx_backend.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/host.h"
}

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
        ops.smp.pcpu_count = [](void *) noexcept -> uint32_t { return 4u; };
        ops.iommu.map_dma = [](void *, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept { return true; };
        ops.iommu.unmap_dma = [](void *, uint16_t, uint64_t, uint64_t) noexcept { return true; };
        ops.iommu.flush_iotlb = [](void *, uint16_t) noexcept { return true; };

        assert(!host_hv.is_ready());
        // Cannot init hvmem before host_hv is ready.
        syle::hvmem mem{};
        assert(mem.init(host_hv, 7u) == syle::hv_status::invalid_state);

        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        // Re-entrant init_backend must be rejected with busy.
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::busy);
        assert(host_hv.is_ready());
        assert(host_hv.caps().vendor == syle::hv_vendor::intel_vmx);
        assert(host_hv.caps().max_pcpus == 4u);
        assert(g_mock.probed == 1u);

        assert(host_hv.enable_on_cpu(0) == syle::hv_status::ok);
        assert(host_hv.enable_on_cpu(1) == syle::hv_status::ok);
        assert(g_mock.enabled_pcpus == 2u);

        // Single per-VM hvmem initialized directly (no make_mem), shared across 2 vCPUs.
        assert(!mem.valid());
        assert(mem.init(host_hv, 7u) == syle::hv_status::ok);
        assert(mem.valid() && mem.bound_to(host_hv));
        assert(mem.space_id() == 7u);
        assert(mem.root_token() == (mem.root_pa() | 0x1eu));

        // Legacy backing API must be mutually exclusive with active Stage-2 mode.
        int dummy_provider = 0;
        assert(!mem.bind_provider(&dummy_provider));
        assert(!mem.open([](void *) { return true; }, nullptr));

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

        // Zero raw hvcpu* pointers: hvcpu_slot is a value-owning handle.
        syle::hvcpu_slot cpu0{};
        syle::hvcpu_slot cpu1{};
        assert(!cpu0.active() && !cpu1.active());

        assert(host_hv.make_cpu(cpu0, 0u, mem) == syle::hv_status::ok);
        assert(cpu0.active());
        // Re-using an occupied slot must be rejected with busy.
        assert(host_hv.make_cpu(cpu0, 99u, mem) == syle::hv_status::busy);

        assert(host_hv.make_cpu(cpu1, 1u, mem) == syle::hv_status::ok);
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
        assert(cpu0->set_sregs(sregs) == syle::hv_status::ok);
        syle::hv_sregs got_sregs{};
        assert(cpu0->get_sregs(got_sregs) == syle::hv_status::ok);
        assert(got_sregs.cr0 == 0x80050033ull && got_sregs.cr3 == 0x100000ull);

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
        // slot occupancy, and hvmem borrow, and isolate cpu0 to cleanup-only (destroy retry) state!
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
        assert(host_hv.make_cpu(cpu0, 2u, mem) == syle::hv_status::ok);
        assert(cpu0.active() && cpu0->vcpu_id() == 2u && mem.active_vcpus() == 2u);
        assert(syle::hv::destroy_cpu(cpu0, mem) == syle::hv_status::ok);
        assert(syle::hv::destroy_cpu(cpu1, mem) == syle::hv_status::ok);
        assert(!cpu0.active() && !cpu1.active() && mem.active_vcpus() == 0u);
        assert(g_mock.cpu_destroys == 3u && g_mock.cpu_state_dtors == 3u);

        // Shutdown host_hv BEFORE mem.destroy(): value-owned stage2_ops must still invoke mmu_destroy (zero dangling pointer),
        // AND restarting the same hv instance increments backend_epoch so old mem cannot be reused for new vCPUs.
        assert(host_hv.disable_on_cpu(1) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0) == syle::hv_status::ok);
        assert(host_hv.caps().has_iommu && host_hv.iommu() != nullptr);
        const uint64_t epoch1 = host_hv.backend_epoch();
        assert(epoch1 > 0u && host_hv.active_mems() == 1u);
        host_hv.shutdown_backend();
        assert(!host_hv.is_ready() && host_hv.backend_epoch() == 0u && host_hv.iommu() == nullptr);
        assert(!mem.bound_to(host_hv));
        assert(host_hv.make_cpu(cpu0, 0u, mem) == syle::hv_status::invalid_state);
        assert(host_hv.make_cpu_as<mock_vmx_backend>(cpu0, 0u, mem) == syle::hv_status::invalid_state);

        // Restart backend on the same hv instance -> strictly newer generation.
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        assert(host_hv.backend_epoch() > epoch1);
        assert(!mem.bound_to(host_hv));
        assert(host_hv.make_cpu(cpu0, 0u, mem) == syle::hv_status::invalid_arg);
        assert(host_hv.make_cpu_as<mock_vmx_backend>(cpu0, 0u, mem) == syle::hv_status::invalid_arg);

        // Same-epoch fallible mmu_destroy: failure must quarantine the root (cleanup-only)
        // so bound_to(), vCPU factories, and map/unmap/protect/flush all fail closed while
        // root_pa and host_hv.active_mems() are retained until retry succeeds.
        syle::hvmem qmem{};
        assert(qmem.init(host_hv, 9u) == syle::hv_status::ok);
        assert(qmem.valid() && !qmem.stage2_quarantined() && qmem.bound_to(host_hv));
        assert(host_hv.active_mems() == 2u);

        g_mock.fail_mmu_destroys = 1u;
        assert(qmem.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(qmem.stage2_quarantined() && !qmem.valid() && !qmem.closed() && qmem.root_pa() != 0u);
        assert(!qmem.bound_to(host_hv));
        assert(host_hv.active_mems() == 2u && g_mock.mmu_destroys == 1u);
        assert(host_hv.make_cpu(cpu0, 0u, qmem) == syle::hv_status::invalid_arg);
        assert(host_hv.make_cpu_as<mock_vmx_backend>(cpu0, 0u, qmem) == syle::hv_status::invalid_arg);
        assert(qmem.map(0x1000u, 0x200000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_state);
        assert(qmem.protect(0x1000u, 0x1000u, {1, 0, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::invalid_state);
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

        // Retry deferred cleanup of old-generation hvmem succeeds cleanly against its owning hv.
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(!mem.stage2_quarantined() && !mem.valid() && mem.closed() && host_hv.active_mems() == 0u);
        assert(g_mock.mmu_destroys == 4u);
        host_hv.shutdown_backend();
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

        syle::hvmem vmx_mem{};
        syle::hvmem svm_mem{};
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

        syle::hvcpu_slot vmx_cpu{};
        syle::hvcpu_slot svm_cpu{};
        // Cross-hv / cross-backend hvmem and mismatched typed factory must be rejected.
        assert(svm_hv.make_cpu(svm_cpu, 0u, vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_hv.make_cpu(vmx_cpu, 0u, svm_mem) == syle::hv_status::invalid_arg);
        assert(svm_hv.make_cpu_as<mock_svm_backend>(svm_cpu, 0u, vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_hv.make_cpu_as<mock_svm_backend>(vmx_cpu, 0u, vmx_mem) == syle::hv_status::invalid_state);

        assert(vmx_hv.make_cpu_as<mock_vmx_backend>(vmx_cpu, 0u, vmx_mem) == syle::hv_status::ok);
        assert(svm_hv.make_cpu(svm_cpu, 0u, svm_mem) == syle::hv_status::ok);
        assert(vmx_cpu->backend_vendor() == syle::hv_vendor::intel_vmx);
        assert(svm_cpu->backend_vendor() == syle::hv_vendor::amd_svm);
        assert(vmx_cpu->bind_pcpu(0u) == syle::hv_status::ok);
        assert(svm_cpu->bind_pcpu(1u) == syle::hv_status::ok);

        syle::hv_exit ex{};
        assert(vmx_cpu->run(ex) == syle::hv_status::ok && ex.reason == syle::exit_reason::cpuid);
        assert(svm_cpu->run(ex) == syle::hv_status::ok && ex.reason == syle::exit_reason::cpuid);

        // Destroying a vCPU slot against a non-owning hvmem must fail-closed and retain borrow.
        assert(vmx_cpu.destroy(svm_mem) == syle::hv_status::invalid_arg);
        assert(svm_cpu.destroy(vmx_mem) == syle::hv_status::invalid_arg);
        assert(vmx_cpu.active() && svm_cpu.active());
        assert(vmx_mem.active_vcpus() == 1u && svm_mem.active_vcpus() == 1u);
        assert(vmx_cpu.destroy(vmx_mem) == syle::hv_status::ok);
        assert(svm_cpu.destroy(svm_mem) == syle::hv_status::ok);
        assert(vmx_mem.active_vcpus() == 0u && svm_mem.active_vcpus() == 0u);
        // Destroying hvmem against a non-owning hv must fail-closed and retain ownership.
        assert(vmx_mem.destroy(svm_hv) == syle::hv_status::invalid_arg);
        assert(svm_mem.destroy(vmx_hv) == syle::hv_status::invalid_arg);
        assert(vmx_mem.valid() && svm_mem.valid());
        assert(vmx_hv.active_mems() == 1u && svm_hv.active_mems() == 1u);
        assert(vmx_mem.destroy(vmx_hv) == syle::hv_status::ok);
        assert(svm_mem.destroy(svm_hv) == syle::hv_status::ok);
        assert(vmx_hv.active_mems() == 0u && svm_hv.active_mems() == 0u);
        vmx_hv.shutdown_backend();
        svm_hv.shutdown_backend();
    }

    void test_cross_lifetime_same_address_epoch_isolation() {
        g_mock = {};
        alignas(syle::hv) unsigned char storage[sizeof(syle::hv)]{};
        syle::host_ops ops{};

        auto *hv1 = new (storage, syle::detail::placement_tag{}) syle::hv();
        assert(hv1->init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        const uint64_t epoch1 = hv1->backend_epoch();
        assert(epoch1 > 0u);
        hv1->shutdown_backend();
        hv1->~hv();

        // Reconstruct a brand-new hv at the exact same address: epoch must never reset or collide.
        auto *hv2 = new (storage, syle::detail::placement_tag{}) syle::hv();
        assert(hv2->init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);
        const uint64_t epoch2 = hv2->backend_epoch();
        assert(epoch2 > epoch1);
        hv2->shutdown_backend();
        hv2->~hv();
    }

    void test_concrete_backends_honest_unsupported() {
        // Verify concrete vmx::backend and svm::backend never fake success or synthesize HLT
        // for unwired ring-0 hardware operations.
        const auto host_vendor = syle::detect_host_vendor();

        syle::hv_caps vmx_caps{};
        const auto vmx_probe_st = syle::vmx::backend::probe(vmx_caps);
        assert(vmx_probe_st == (host_vendor == syle::hv_vendor::intel_vmx ? syle::hv_status::ok : syle::hv_status::unsupported));

        syle::hv_caps svm_caps{};
        const auto svm_probe_st = syle::svm::backend::probe(svm_caps);
        assert(svm_probe_st == (host_vendor == syle::hv_vendor::amd_svm ? syle::hv_status::ok : syle::hv_status::unsupported));

        uint64_t root_pa = 0xdeadbeefull;
        uint64_t root_token = 0xdeadbeefull;
        const syle::host_ops empty_ops{};
        const syle::hv_caps default_caps{};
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

        assert(syle::svm::backend::enable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::disable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_init(empty_ops, default_caps, 1u, root_pa, root_token) ==
               syle::hv_status::unsupported);
        assert(root_pa == 0u && root_token == 0u);
        assert(syle::svm::backend::mmu_map(0x1000u, 0x0u, 0x10000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_flush(1u, 0x1000u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_destroy(0x1000u) == syle::hv_status::unsupported);

        // Shadow cpu_state staging works honestly; ring-0 bind/unbind/run return unsupported / not_bound.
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

    void test_hvmem_legacy_stage2_mutual_exclusion() {
        syle::hv host_hv{};
        syle::host_ops ops{};
        assert(host_hv.init_backend<mock_vmx_backend>(ops) == syle::hv_status::ok);

        syle::physical_backing_ops backing{};
        backing.empty = [](void *) { return true; };
        backing.ready = [](void *) { return true; };
        backing.quarantined = [](void *) { return false; };
        backing.release = [](void *) { return true; };
        syle::memory_consumers consumers{};

        syle::hvmem legacy_mem(backing, consumers);
        // Legacy-constructed hvmem must reject Stage-2 init(), destroy(), and release_managed().
        assert(legacy_mem.init(host_hv, 1u) == syle::hv_status::invalid_state);
        assert(legacy_mem.destroy(host_hv) == syle::hv_status::invalid_state);
        assert(legacy_mem.release_managed(host_hv) == syle::hv_status::invalid_state);

        // Empty hvmem remains idempotent on both destroy() and release_managed().
        syle::hvmem empty_mem{};
        assert(empty_mem.destroy(host_hv) == syle::hv_status::ok);
        assert(empty_mem.release_managed(host_hv) == syle::hv_status::ok);

        // Typed Stage-2 hvmem must reject release_managed() without wiping root/owner/active_mems.
        g_mock = {};
        syle::hvmem typed_mem{};
        assert(typed_mem.init(host_hv, 7u) == syle::hv_status::ok);
        const uint64_t saved_pa = typed_mem.root_pa();
        const uint64_t saved_tok = typed_mem.root_token();
        assert(saved_pa != 0u && saved_tok != 0u && host_hv.active_mems() == 1u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::invalid_state);
        assert(typed_mem.valid() && typed_mem.bound_to(host_hv));
        assert(typed_mem.root_pa() == saved_pa && typed_mem.root_token() == saved_tok);
        assert(host_hv.active_mems() == 1u);

        // Quarantined typed hvmem must also reject release_managed() and remain retryable via destroy().
        g_mock.fail_mmu_destroys = 1u;
        assert(typed_mem.destroy(host_hv) == syle::hv_status::hw_fault);
        assert(typed_mem.stage2_quarantined() && host_hv.active_mems() == 1u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::invalid_state);
        assert(typed_mem.stage2_quarantined() && typed_mem.root_pa() == saved_pa);
        assert(host_hv.active_mems() == 1u);

        assert(typed_mem.destroy(host_hv) == syle::hv_status::ok);
        assert(!typed_mem.valid() && !typed_mem.stage2_quarantined() && host_hv.active_mems() == 0u);
        assert(typed_mem.release_managed(host_hv) == syle::hv_status::ok);

        host_hv.shutdown_backend();
    }

    struct fake_pci_dev {
            uint32_t regs[64]{};
            uint32_t bar0_mask{0xfffff000u};
            bool probing_bar0{};
            uint32_t iommu_maps{};
            uint32_t iommu_unmaps{};
            uint32_t iommu_flushes{};
            uint32_t fail_flushes{};
            uint32_t fail_unmaps{};
    };

    void test_hvdev_passthrough() {
        fake_pci_dev dev{};
        dev.regs[0x00 / 4] = 0x12348086u;  // Vendor/Device
        dev.regs[0x04 / 4] = 0x00100006u;  // Command (MEM+BM) + Status (CapList)
        dev.regs[0x10 / 4] = 0xfe000000u;  // BAR0 32-bit MMIO (4 KiB)
        dev.regs[0x34 / 4] = 0x40u;        // Cap pointer -> 0x40
        dev.regs[0x40 / 4] = 0x00005005u;  // MSI cap (id=0x05, next=0x50)
        dev.regs[0x50 / 4] = 0x00030011u;  // MSI-X cap (id=0x11, next=0x00, table size = 3 + 1 = 4)

        syle::pci_cfg_ops cfg{};
        cfg.ctx = &dev;
        cfg.read32 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            if (off == 0x10u && d->probing_bar0)
                return d->bar0_mask;
            return d->regs[off / 4u];
        };
        cfg.write32 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t val) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            if (off == 0x10u) {
                if (val == 0xffffffffu) {
                    d->probing_bar0 = true;
                } else {
                    d->probing_bar0 = false;
                    d->regs[off / 4u] = val;
                }
                return;
            }
            if (off >= 0x14u && off <= 0x24u)
                return;  // Unimplemented BAR1..BAR5 remain hardwired to 0.
            d->regs[off / 4u] = val;
        };
        cfg.write16 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t val) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            const uint32_t shift = (off & 2u) * 8u;
            uint32_t r = d->regs[off / 4u];
            r = (r & ~(0xffffu << shift)) | (static_cast<uint32_t>(val) << shift);
            d->regs[off / 4u] = r;
        };

        syle::iommu_ops iommu{};
        iommu.ctx = &dev;
        iommu.map_dma = [](void *ctx, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept {
            ++static_cast<fake_pci_dev *>(ctx)->iommu_maps;
            return true;
        };
        iommu.unmap_dma = [](void *ctx, uint16_t, uint64_t, uint64_t) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            ++d->iommu_unmaps;
            if (d->fail_unmaps > 0) {
                --d->fail_unmaps;
                return false;
            }
            return true;
        };
        iommu.flush_iotlb = [](void *ctx, uint16_t) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            ++d->iommu_flushes;
            if (d->fail_flushes > 0) {
                --d->fail_flushes;
                return false;
            }
            return true;
        };

        syle::hvdev pt{};
        // Invalid BDF must be rejected.
        assert(pt.probe({0u, 1u, 32u, 0u}, cfg) == syle::hv_status::invalid_arg);
        assert(pt.probe({0u, 1u, 2u, 8u}, cfg) == syle::hv_status::invalid_arg);

        const syle::pci_bdf bdf{0u, 1u, 2u, 0u};
        assert(pt.probe(bdf, cfg) == syle::hv_status::ok);
        assert(pt.probed());
        assert(pt.msi_cap() == 0x40u && pt.msix_cap() == 0x50u);
        assert(pt.msix_table_size() == 4u);

        syle::pci_bar_info bar0{};
        assert(pt.read_bar(0, bar0) == syle::hv_status::ok);
        assert(bar0.is_mmio && bar0.hpa == 0xfe000000ull && bar0.size == 0x1000ull);

        assert(pt.quiesce_and_reset(10u) == syle::hv_status::ok);

        // Unaligned DMA mapping must be rejected.
        assert(pt.bind_iommu(iommu, 0x100u, 0x1000000u, 0x2000u, 0x3u) == syle::hv_status::invalid_arg);

        // Failure-retention on bind_iommu flush_iotlb failure:
        // Case A: rollback unmap + rollback flush both succeed -> clean drop (count stays 0).
        dev.fail_flushes = 1u;
        assert(pt.bind_iommu(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == syle::hv_status::hw_fault);
        assert(!pt.iommu_bound() && pt.dma_mapping_count() == 0u);

        // Case B: flush fails and rollback unmap also fails -> retain ownership and quarantine device!
        uint32_t q_msix_table[16]{};
        dev.fail_flushes = 1u;
        dev.fail_unmaps = 1u;
        assert(pt.bind_iommu(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == syle::hv_status::hw_fault);
        assert(pt.iommu_bound() && pt.iommu_quarantined() && pt.dma_mapping_count() == 1u);
        assert(pt.bind_iommu(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == syle::hv_status::invalid_state);
        assert(pt.configure_msix(q_msix_table, 0u, 0xfee00000ull, 0x40u, false) == syle::hv_status::invalid_state);
        assert(pt.quiesce_and_reset(10u) == syle::hv_status::ok);
        assert(pt.unbind_iommu(0x800000u, 0x10000u) == syle::hv_status::ok);
        assert(!pt.iommu_bound() && !pt.iommu_quarantined() && pt.dma_mapping_count() == 0u);

        // Case C: flush fails, rollback unmap succeeds, rollback flush ALSO fails -> quarantine with unmapped=true!
        dev.fail_flushes = 2u;
        assert(pt.bind_iommu(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == syle::hv_status::hw_fault);
        assert(pt.iommu_bound() && pt.iommu_quarantined() && pt.dma_mapping_count() == 1u);
        assert(pt.bind_iommu(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == syle::hv_status::invalid_state);
        const uint32_t unmaps_before = dev.iommu_unmaps;
        assert(pt.unbind_iommu(0x800000u, 0x10000u) == syle::hv_status::ok);
        assert(dev.iommu_unmaps == unmaps_before);  // Did not double-call unmap_dma!
        assert(!pt.iommu_bound() && !pt.iommu_quarantined() && pt.dma_mapping_count() == 0u);

        // Multi-range DMA mappings, overlap rejection, and busy re-probe guard.
        assert(pt.bind_iommu(iommu, 0x0u, 0x1000000u, 0x200000u, 0x3u) == syle::hv_status::ok);
        assert(pt.bind_iommu(iommu, 0x100000u, 0x2000000u, 0x100000u, 0x3u) == syle::hv_status::busy);
        assert(pt.bind_iommu(iommu, 0x400000u, 0x2000000u, 0x100000u, 0x3u) == syle::hv_status::ok);
        assert(pt.iommu_bound() && pt.dma_mapping_count() == 2u);
        assert(pt.probe(bdf, cfg) == syle::hv_status::busy);

        // MSI-X bounds validation.
        uint32_t msix_table[16]{};
        assert(pt.configure_msix(msix_table, 1u, 0xfee00000ull, 0x41u, false) == syle::hv_status::ok);
        assert(msix_table[4] == 0xfee00000u && msix_table[5] == 0u && msix_table[6] == 0x41u && msix_table[7] == 0u);
        assert(pt.configure_msix(msix_table, 4u, 0xfee00000ull, 0x42u, false) == syle::hv_status::invalid_arg);

        // Unbinding an unmapped range is rejected; unbinding both active ranges clears iommu_bound.
        assert(pt.unbind_iommu(0x900000u, 0x1000u) == syle::hv_status::invalid_arg);
        assert(pt.unbind_iommu(0x0u, 0x200000u) == syle::hv_status::ok);
        assert(pt.iommu_bound() && pt.dma_mapping_count() == 1u);

        // Simulate IOTLB flush failure on unbind: quarantine device and retry must NOT double-call unmap_dma.
        dev.fail_flushes = 1u;
        const uint32_t unmaps_before_retry = dev.iommu_unmaps;
        assert(pt.unbind_iommu(0x400000u, 0x100000u) == syle::hv_status::hw_fault);
        assert(pt.iommu_bound() && pt.iommu_quarantined() && pt.dma_mapping_count() == 1u);
        assert(pt.bind_iommu(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == syle::hv_status::invalid_state);
        assert(pt.configure_msix(msix_table, 0u, 0xfee00000ull, 0x40u, false) == syle::hv_status::invalid_state);
        assert(dev.iommu_unmaps == unmaps_before_retry + 1u);
        assert(pt.unbind_iommu(0x400000u, 0x100000u) == syle::hv_status::ok);
        assert(!pt.iommu_bound() && !pt.iommu_quarantined() && pt.dma_mapping_count() == 0u);
        assert(dev.iommu_unmaps == unmaps_before_retry + 1u);

        // Re-probe succeeds once all IOMMU mappings are unbound.
        assert(pt.probe(bdf, cfg) == syle::hv_status::ok);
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
        syle::hvmem mem1{};
        syle::hvmem mem2{};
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
        hv_ept_view view{{&pool, nullptr, test_ept_page_pool::map_hpa, test_ept_page_pool::owns_hpa},
                         mem1.root_pa(), 48u, true};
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

        // 6. Cross-comparison with legacy make_ept_mmu(vmx::ept&) on identical mapping sequence.
        test_ept_page_pool legacy_pool{};
        syle::vmx::ept legacy_ept{};
        const syle::vmx::ept_caps lcaps{48u, true, true, true, true};
        const hv_ept_pages lpages{
            &legacy_pool,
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
        const syle::vmx::ept_control lctrl{
            &legacy_pool,
            [](void *) noexcept { return true; },
            [](void *raw, uint64_t eptp) noexcept {
                return test_ept_page_pool::broadcast_invept(raw, 11u, eptp);
            },
            [](void *) noexcept { return true; },
            [](void *raw) noexcept {
                auto &self = *static_cast<test_ept_page_pool *>(raw);
                for (size_t i = 0; i < test_ept_page_pool::kCap; ++i) {
                    if (self.in_use[i])
                        test_ept_page_pool::free_page(raw, test_ept_page_pool::hpa_of(i), self.storage[i]);
                }
                return true;
            },
        };
        assert(legacy_ept.initialize(lcaps, lpages, lctrl));
        auto legacy_mmu = syle::make_ept_mmu(legacy_ept);
        assert(legacy_mmu.map(0x200000u, 0x400000u, 0x200000u, 3u, 6u, true) == syle::hv::mmu_rc::ok);
        assert(legacy_mmu.prot(0x201000u, 0x1000u, 5u) == syle::hv::mmu_rc::ok);
        syle::hv::mmu_map lm{};
        assert(legacy_mmu.xlate(0x201000u, lm) == syle::hv::mmu_rc::ok);
        assert(hv_ept_query(&view, 0x201000u, &m) == HV_EPT_OK);
        assert(lm.hpa == m.hpa && lm.shift == m.page_shift && lm.perm == m.permissions && lm.mtype == m.memory_type);
        assert(legacy_mmu.try_close());
        assert(legacy_pool.free_count == legacy_pool.alloc_count);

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

        host_hv.shutdown_backend();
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
            bool fail_vmclear_on_active{};

            static constexpr size_t kMaxFields = 64;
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

            static bool capture(void *, lvh_host *h) noexcept {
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

            static bool read_msr(void *, uint32_t msr, uint64_t *out) noexcept {
                switch (msr) {
                    case 0x3au: *out = 5ull; return true;
                    case 0x480u: *out = 1ull | (6ull << 50) | (4096ull << 32); return true;
                    case 0x481u:
                    case 0x482u:
                    case 0x483u:
                    case 0x484u:
                    case 0x485u:
                    case 0x48bu:
                    case 0x48cu: *out = 0ull; return true;
                    case 0x486u: *out = 0x80000001ull; return true;
                    case 0x487u: *out = 0xffffffffull; return true;
                    case 0x488u: *out = (1ull << 13); return true;
                    case 0x489u: *out = 0xffffffffull; return true;
                    case 0x277u: *out = 0x0007040600070406ull; return true;
                    case 0xc0000080u: *out = 0x500ull; return true;
                    case 0xc0000100u:
                    case 0xc0000101u:
                    case 0x174u:
                    case 0x175u:
                    case 0x176u:
                    case 0x1d9u: *out = 0ull; return true;
                    default: return false;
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
                if (self.fail_vmwrite)
                    return false;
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
        lvh_context session{};
        lvh_ops vmx_ops{};
        vmx_ops.context = &hw;
        vmx_ops.memory = {&hw, test_vmx_pcpu_hw::mem_alloc, test_vmx_pcpu_hw::mem_release, test_vmx_pcpu_hw::mem_map,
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

        syle::vmx::backend::pcpu_transport transport{
            &session, &vmx_ops, &hw, test_vmx_pcpu_hw::vmread, test_vmx_pcpu_hw::enter,
        };
        assert(syle::vmx::backend::register_pcpu(0u, transport) == syle::hv_status::ok);
        assert(syle::vmx::backend::register_pcpu(0u, transport) == syle::hv_status::busy);

        syle::host_ops ops{};
        ops.pages = {&ept_pool, test_ept_page_pool::alloc_page, test_ept_page_pool::free_page};
        ops.smp.broadcast_invept = test_ept_page_pool::broadcast_invept;
        ops.smp.ctx = &ept_pool;

        syle::hv host_hv{};
        assert(host_hv.init_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);

        // 1. Enable pCPU 0 via single vmx_session implementation.
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::ok);
        assert(session.cpu.active && session.cpu.page != 0 && hw.vmxon_active);
        assert(host_hv.enable_on_cpu(0u) == syle::hv_status::busy);
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::busy);

        // 2. Create real EPT + vCPU and bind to pCPU 0.
        syle::hvmem mem{};
        assert(mem.init(host_hv, 3u) == syle::hv_status::ok);
        syle::hvcpu_slot slot{};
        assert(host_hv.make_cpu(slot, 7u, mem) == syle::hv_status::ok);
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

        // 4b. EPT quiescent/detached guards: refuse Stage-2 destroy while vCPU is bound/attached.
        assert(syle::vmx::backend::mmu_destroy(mem.root_pa()) == syle::hv_status::hw_fault);

        // 5. Partial unbind failure (INVEPT fails after VMCLEAR) -> quarantine -> VMCS page release failure retains page & root borrow -> retry succeeds.
        hw.fail_invept = true;
        const uint32_t vmclear_before_unbind = hw.vmclear_calls;
        assert(slot->unbind_pcpu() == syle::hv_status::hw_fault);
        assert(slot->quarantined());
        assert(hw.vmclear_calls == vmclear_before_unbind + 1u);
        assert(slot->run(ex) == syle::hv_status::invalid_state);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::busy);

        hw.fail_invept = false;
        hw.fail_release = true;
        assert(syle::hv::destroy_cpu(slot, mem) == syle::hv_status::hw_fault);
        assert(slot.active() && slot->quarantined());
        assert(hw.free_count == 0u);  // VMCS page retained for retry!
        assert(mem.destroy(host_hv) == syle::hv_status::busy);  // Root borrow retained!
        assert(syle::vmx::backend::mmu_destroy(mem.root_pa()) == syle::hv_status::hw_fault);  // Still attached!

        hw.fail_release = false;
        assert(syle::hv::destroy_cpu(slot, mem) == syle::hv_status::ok);
        assert(!slot.active());
        assert(hw.vmclear_calls == vmclear_before_unbind + 1u);  // VMCLEAR not replayed on retry!

        // 6. Clean teardown: hvmem -> disable_on_cpu -> unregister_pcpu -> shutdown_backend.
        assert(mem.destroy(host_hv) == syle::hv_status::ok);
        assert(host_hv.disable_on_cpu(0u) == syle::hv_status::ok);
        assert(!session.cpu.active && session.cpu.page == 0 && !hw.vmxon_active);
        assert(hw.free_count == hw.alloc_count && hw.alloc_count == 2u);  // VMXON + VMCS pages both freed!
        assert(syle::vmx::backend::unregister_pcpu(0u) == syle::hv_status::ok);
        host_hv.shutdown_backend();
    }


    void test_vmx_backend_managed_stage2_space() {
        static_assert(syle::vmx::backend::kMaxPcpus == SYLE_HMP_MAX_LANES && syle::vmx::backend::kMaxPcpus >= 128u,
                      "vmx::backend::kMaxPcpus must match unified 128-CPU SYLE_HMP_MAX_LANES contract");
        test_ept_page_pool pool{};
        syle::vmx::backend::stage2_space space{};
        assert(!space.active());
        assert(space.acquire() == syle::hv_status::ok);
        assert(space.active());
        // Re-acquiring an already active single-ownership handle must fail with busy.
        assert(space.acquire() == syle::hv_status::busy);

        // At most one borrowed hv::mmu view may be active at a time.
        syle::hv::mmu mmu{};
        syle::hv::mmu dup{};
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
            [](void *) noexcept { return true; },
            [](void *raw, uint64_t eptp) noexcept {
                return test_ept_page_pool::broadcast_invept(raw, 7u, eptp);
            },
            [](void *) noexcept { return true; },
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
        not_quiescent.quiescent = [](void *) noexcept { return false; };
        assert(space.init(caps, pages, not_quiescent, bad_eptp) == syle::hv_status::hw_fault);
        assert(mmu.closed() && !space.can_edit());

        uint64_t eptp1 = 0;
        assert(space.init(caps, pages, ctrl, eptp1) == syle::hv_status::ok);
        assert(eptp1 != 0 && space.can_edit());
        assert(mmu.map(0x1000u, 0x200000u, 0x1000u, 3u, 6u, true) == syle::hv::mmu_rc::ok);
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

        syle::hv::mmu_map xlated{};
        assert(space.translate(0x1000u, xlated) == syle::hv::mmu_rc::ok);
        assert(xlated.hpa == 0x200000u);

        // External-backing managed spaces cannot be destroyed via mmu_destroy or released while still open.
        const uint64_t root_pa1 = eptp1 & ~UINT64_C(0xfff);
        assert(syle::vmx::backend::mmu_destroy(root_pa1) == syle::hv_status::invalid_state);
        assert(space.release() == syle::hv_status::busy);

        // Revoking must invalidate previously issued copies of hv::mmu, even across subsequent re-borrow.
        syle::hv::mmu stale_copy = mmu;
        assert(stale_copy.bound() && stale_copy.xlate(0x1000u, xlated) == syle::hv::mmu_rc::ok);
        space.revoke_mmu();
        assert(!mmu.bound() && !stale_copy.bound());
        assert(stale_copy.xlate(0x1000u, xlated) == syle::hv::mmu_rc::inval);
        assert(stale_copy.map(0x2000u, 0x201000u, 0x1000u, 3u, 6u, true) == syle::hv::mmu_rc::inval);
        assert(stale_copy.unmap(0x1000u, 0x1000u) == syle::hv::mmu_rc::inval);
        assert(stale_copy.prot(0x1000u, 0x1000u, 1u) == syle::hv::mmu_rc::inval);
        assert(stale_copy.retype(0x1000u, 0x1000u, 6u) == syle::hv::mmu_rc::inval);
        assert(!stale_copy.can_edit() && !stale_copy.sync() && !stale_copy.pub() && !stale_copy.try_close());
        assert(!stale_copy.ready() && stale_copy.failed() && stale_copy.closed() && stale_copy.root_pa() == 0u);

        syle::hv::mmu mmu2{};
        assert(space.borrow_mmu(mmu2) == syle::hv_status::ok);
        assert(mmu2.bound() && mmu2.xlate(0x1000u, xlated) == syle::hv::mmu_rc::ok);
        // Stale copy from generation 1 remains permanently invalid even while generation 2 is active.
        assert(!stale_copy.bound() && stale_copy.xlate(0x1000u, xlated) == syle::hv::mmu_rc::inval);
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
                size_t invalidate_count{};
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
            [](void *raw) noexcept -> bool { return static_cast<pool_state *>(raw)->quiescent; },
            [](void *raw, uint64_t) noexcept -> bool {
                ++static_cast<pool_state *>(raw)->invalidate_count;
                return true;
            },
            [](void *raw) noexcept -> bool { return static_cast<pool_state *>(raw)->detached; },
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

        syle::hvmem mem{};
        assert(!mem.managed_active() && mem.closed());
        assert(mem.acquire_managed(host) == syle::hv_status::ok);
        assert(mem.managed_active() && !mem.closed() && host.active_mems() == 1u);
        assert(mem.acquire_managed(host) == syle::hv_status::invalid_state);

        syle::hv::mmu mmu{};
        assert(mem.borrow_mmu(mmu) == syle::hv_status::ok && mmu.bound());
        syle::hv::mmu dup{};
        assert(mem.borrow_mmu(dup) == syle::hv_status::busy && !dup.bound());

        uint64_t eptp = 0;
        assert(mem.init_managed(48u, table_ops, ctrl_ops, eptp) == syle::hv_status::ok);
        assert(eptp != 0 && mem.root_token() == eptp && mem.valid() && mem.bound_to(host));
        assert(!mem.bound_to(other_host));
        assert(mem.can_edit());
        assert(mmu.map(0x2000u, 0x202000u, 0x1000u, 3u, 6u, true) == syle::hv::mmu_rc::ok);
        syle::hv::mmu_map xlated{};
        assert(mem.translate(0x2000u, xlated) == syle::hv::mmu_rc::ok && xlated.hpa == 0x202000u);
        assert(mmu.pub() && mmu.ready());

        // Standard destroy() rejects managed hvmem; wrong host rejects release_managed(); unclosed/borrowed returns busy.
        assert(mem.destroy(host) == syle::hv_status::invalid_state);
        assert(mem.release_managed(other_host) == syle::hv_status::invalid_arg);
        assert(mem.release_managed(host) == syle::hv_status::busy);

        // Closing via the borrowed hv::mmu view must immediately clear live root_pa/root_token/valid/bound_to.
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
        // (1) Pre-publish initial BSP make_cpu must still be admitted;
        // (2) Failed close via close_managed() OR borrowed mmu.try_close() retains root/ownership
        //     for retry while immediately rejecting new make_cpu / cpu_init admission.
        bool fail_release_tables = false;
        struct retry_ctx {
            pool_state *pool;
            bool *fail_release;
        } rctx{&pool, &fail_release_tables};
        const syle::stage2_control_ops gated_ctrl_ops{
            &rctx,
            [](void *raw) noexcept -> bool { return static_cast<retry_ctx *>(raw)->pool->quiescent; },
            [](void *raw, uint64_t) noexcept -> bool {
                ++static_cast<retry_ctx *>(raw)->pool->invalidate_count;
                return true;
            },
            [](void *raw) noexcept -> bool { return static_cast<retry_ctx *>(raw)->pool->detached; },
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
        syle::hvcpu_slot bsp_slot{};
        assert(host.make_cpu(bsp_slot, 0u, mem) == syle::hv_status::ok);
        assert(mem.active_vcpus() == 1u);
        assert(bsp_slot.destroy(mem) == syle::hv_status::ok);
        assert(mem.active_vcpus() == 0u);

        // Path A: close_managed() enters closing and fails release_tables -> root/owner retained, new vCPU rejected.
        fail_release_tables = true;
        assert(mem.close_managed() == syle::hv_status::hw_fault);
        assert(mem.root_token() == eptp2 && mem.bound_to(host) && !mem.accepts_vcpu());
        assert(host.make_cpu(bsp_slot, 0u, mem) == syle::hv_status::invalid_state);
        assert(!bsp_slot.active() && mem.active_vcpus() == 0u);
        syle::vmx::backend::cpu_state direct_cpu{};
        assert(syle::vmx::backend::cpu_init(direct_cpu, 0u, eptp2) == syle::hv_status::invalid_state);
        // Retry succeeds cleanly once release_tables recovers.
        fail_release_tables = false;
        assert(mem.close_managed() == syle::hv_status::ok);
        assert(mem.root_token() == 0u && !mem.bound_to(host) && !mem.accepts_vcpu());

        // Path B: borrowed mmu.try_close() enters closing and fails release_tables -> shared backend state rejects make_cpu.
        uint64_t eptp3 = 0;
        assert(mem.init_managed(48u, table_ops, gated_ctrl_ops, eptp3) == syle::hv_status::ok);
        assert(eptp3 != 0 && mem.bound_to(host) && mem.accepts_vcpu());
        fail_release_tables = true;
        assert(!mmu.try_close());
        assert(mem.root_token() == eptp3 && mem.bound_to(host) && !mem.accepts_vcpu());
        assert(host.make_cpu(bsp_slot, 0u, mem) == syle::hv_status::invalid_state);
        assert(!bsp_slot.active() && mem.active_vcpus() == 0u);
        fail_release_tables = false;
        assert(mmu.try_close() && mmu.closed());
        assert(mem.root_token() == 0u && !mem.bound_to(host) && !mem.accepts_vcpu());
        assert(mem.close_managed() == syle::hv_status::ok);
        mem.revoke_mmu();
        assert(mem.release_managed(host) == syle::hv_status::ok);
        assert(host.active_mems() == 0u);

        host.shutdown_backend();
        other_host.shutdown_backend();
    }

}  // namespace

int main() {
    test_mock_backend_and_shared_hvmem();
    test_dual_hv_instance_isolation();
    test_cross_lifetime_same_address_epoch_isolation();
    test_concrete_backends_honest_unsupported();
    test_vmx_backend_stage2_ept_vertical();
    test_vmx_backend_managed_stage2_space();
    test_hvmem_managed_stage2_lifecycle();
    test_vmx_backend_pcpu_and_vcpu_vertical();
    test_hvmem_legacy_stage2_mutual_exclusion();
    test_hvdev_passthrough();
    std::puts("hv_core_design: PASS");
    return 0;
}
