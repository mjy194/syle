#include <cassert>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

#include "../hv/hv.hpp"
#include "../hv/hvdev.hpp"
#include "../hv/svm/svm_backend.hpp"
#include "../hv/vmx/vmx_backend.hpp"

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

            static syle::hv_status mmu_init(uint16_t space_id, uint64_t &root_pa, uint64_t &root_token) noexcept {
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

            static void cpu_destroy(cpu_state &cpu) noexcept {
                ++g_mock.cpu_destroys;
                cpu.pcpu_id = -1;
                cpu.root_token = 0;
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
        assert(syle::vmx::backend::enable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::vmx::backend::disable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::vmx::backend::mmu_init(1u, root_pa, root_token) == syle::hv_status::unsupported);
        assert(root_pa == 0u && root_token == 0u);
        assert(syle::vmx::backend::mmu_map(0x1000u, 0x0u, 0x10000u, 0x1000u, {1, 1, 0, syle::mem_cache_type::wb}) ==
               syle::hv_status::unsupported);
        assert(syle::vmx::backend::mmu_flush(1u, 0x101eu) == syle::hv_status::unsupported);
        assert(syle::vmx::backend::mmu_destroy(0x1000u) == syle::hv_status::unsupported);

        assert(syle::svm::backend::enable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::disable_pcpu(0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::mmu_init(1u, root_pa, root_token) == syle::hv_status::unsupported);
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
        syle::vmx::backend::cpu_destroy(vmx_cpu);

        syle::svm::backend::cpu_state svm_cpu{};
        assert(syle::svm::backend::cpu_bind(svm_cpu, 0u) == syle::hv_status::invalid_state);
        assert(syle::svm::backend::cpu_init(svm_cpu, 0u, 0x101eu) == syle::hv_status::invalid_arg);
        assert(syle::svm::backend::cpu_init(svm_cpu, 0u, 0x1000u) == syle::hv_status::ok);
        assert(syle::svm::backend::cpu_bind(svm_cpu, 0u) == syle::hv_status::unsupported);
        assert(syle::svm::backend::cpu_run(svm_cpu, ex) == syle::hv_status::not_bound);
        syle::svm::backend::cpu_destroy(svm_cpu);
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
        // Legacy-constructed hvmem must reject Stage-2 init().
        assert(legacy_mem.init(host_hv, 1u) == syle::hv_status::invalid_state);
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

    template <typename Fn>
    void expect_trap(Fn &&fn) {
        const pid_t pid = ::fork();
        assert(pid >= 0);
        if (pid == 0) {
            fn();
            ::_exit(0);
        }
        int status = 0;
        assert(::waitpid(pid, &status, 0) == pid);
        assert(WIFSIGNALED(status));
        const int sig = WTERMSIG(status);
        assert(sig == SIGILL || sig == SIGTRAP);
    }

    void test_fail_stop_destructors() {
        // Destroying an occupied hvcpu_slot must fail-stop via __builtin_trap().
        expect_trap([] {
            syle::hv host_hv{};
            syle::host_ops ops{};
            if (host_hv.init_backend<mock_vmx_backend>(ops) != syle::hv_status::ok)
                ::_exit(2);
            syle::hvmem mem{};
            if (mem.init(host_hv, 1u) != syle::hv_status::ok)
                ::_exit(3);
            {
                syle::hvcpu_slot leaked_slot{};
                if (host_hv.make_cpu(leaked_slot, 0u, mem) != syle::hv_status::ok)
                    ::_exit(4);
            }
            ::_exit(5);
        });

        // Destroying an hvdev with active DMA mappings must fail-stop via __builtin_trap().
        expect_trap([] {
            fake_pci_dev dev{};
            dev.regs[0x00 / 4] = 0x12348086u;
            dev.regs[0x04 / 4] = 0x00000006u;
            dev.regs[0x10 / 4] = 0xfe000000u;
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
                    return;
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
            iommu.map_dma = [](void *, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept { return true; };
            iommu.unmap_dma = [](void *, uint16_t, uint64_t, uint64_t) noexcept { return true; };
            iommu.flush_iotlb = [](void *, uint16_t) noexcept { return true; };
            {
                syle::hvdev leaked_dev{};
                if (leaked_dev.probe({0u, 0u, 1u, 0u}, cfg) != syle::hv_status::ok)
                    ::_exit(2);
                if (leaked_dev.bind_iommu(iommu, 0x10000u, 0x20000u, 0x1000u, 0x3u) != syle::hv_status::ok)
                    ::_exit(3);
            }
            ::_exit(4);
        });

        // Destroying an hv while an owned Stage-2 hvmem root is still active must fail-stop via __builtin_trap().
        expect_trap([] {
            syle::hvmem leaked_mem{};
            {
                syle::hv dying_hv{};
                syle::host_ops ops{};
                if (dying_hv.init_backend<mock_vmx_backend>(ops) != syle::hv_status::ok)
                    ::_exit(2);
                if (leaked_mem.init(dying_hv, 1u) != syle::hv_status::ok)
                    ::_exit(3);
            }
            ::_exit(4);
        });
    }

}  // namespace

int main() {
    test_mock_backend_and_shared_hvmem();
    test_dual_hv_instance_isolation();
    test_cross_lifetime_same_address_epoch_isolation();
    test_concrete_backends_honest_unsupported();
    test_hvmem_legacy_stage2_mutual_exclusion();
    test_hvdev_passthrough();
    test_fail_stop_destructors();
    std::puts("hv_core_design: PASS");
    return 0;
}
