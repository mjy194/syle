#include "../../hvpp/mach/host_mach.cpp"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {

    struct mock_mmu_state {
        unsigned maps{};
        unsigned unmaps{};
        unsigned closes{};
        bool fail_unmap{};
        bool fail_close{};
        bool published{true};
        bool failed{};
        bool closed{};
    } g_mmu{};

    constexpr syle::hv_mmu_ops kMockMmuOps{
        [](void *raw, uint64_t, uint64_t, uint64_t, uint8_t, uint8_t, bool) noexcept {
            ++static_cast<mock_mmu_state *>(raw)->maps;
            return syle::hv_mmu_rc::ok;
        },
        [](void *raw, uint64_t, uint64_t) noexcept {
            auto &m = *static_cast<mock_mmu_state *>(raw);
            ++m.unmaps;
            if (m.fail_unmap) {
                m.failed = true;
                return syle::hv_mmu_rc::fail;
            }
            return syle::hv_mmu_rc::ok;
        },
        [](void *, uint64_t, uint64_t, uint8_t) noexcept { return syle::hv_mmu_rc::ok; },
        [](void *, uint64_t, uint64_t, uint8_t) noexcept { return syle::hv_mmu_rc::ok; },
        [](const void *, uint64_t, syle::hv_mmu_map &) noexcept { return syle::hv_mmu_rc::miss; },
        [](void *raw) noexcept {
            const auto &m = *static_cast<const mock_mmu_state *>(raw);
            return !m.closed && !m.failed;
        },
        [](void *) noexcept { return true; },
        [](void *raw) noexcept {
            static_cast<mock_mmu_state *>(raw)->published = true;
            return true;
        },
        [](void *raw) noexcept {
            auto &m = *static_cast<mock_mmu_state *>(raw);
            ++m.closes;
            if (m.fail_close)
                return false;
            m.closed = true;
            return true;
        },
        [](const void *raw) noexcept {
            const auto &m = *static_cast<const mock_mmu_state *>(raw);
            return m.published && !m.closed && !m.failed;
        },
        [](const void *raw) noexcept { return static_cast<const mock_mmu_state *>(raw)->failed; },
        [](const void *raw) noexcept { return static_cast<const mock_mmu_state *>(raw)->closed; },
        [](const void *) noexcept { return UINT64_C(0x200000); },
    };

    struct mock_hv_backend {
        struct cpu_state {};
        static constexpr syle::hv_vendor vendor = syle::hv_vendor::intel_vmx;
        static inline bool fail_cpu_init{};
        static inline bool fail_mmu_release{};

        static syle::hv_status probe(syle::hv_caps &caps) noexcept {
            caps.phys_addr_bits = 48u;
            return syle::hv_status::ok;
        }
        static syle::hv_status enable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status disable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }

        static syle::hv_status mmu_init(const syle::host_ops &, const syle::hv_caps &, uint16_t,
                                        uint64_t &root_pa, uint64_t &root_token) noexcept {
            root_pa = UINT64_C(0x200000);
            root_token = root_pa | 0x1eu;
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_destroy(uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_map(uint64_t, uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_unmap(uint64_t, uint64_t, uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_protect(uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_flush(uint16_t, uint64_t) noexcept { return syle::hv_status::ok; }

        static syle::hv_status mmu_managed_acquire(uint32_t &out_slot) noexcept {
            out_slot = 0u;
            g_mmu.closed = false;
            g_mmu.failed = false;
            g_mmu.published = true;
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_managed_init(uint32_t, unsigned, const syle::stage2_table_ops &,
                                                const syle::stage2_control_ops &, uint64_t &root_pa,
                                                uint64_t &root_token) noexcept {
            root_pa = UINT64_C(0x200000);
            root_token = root_pa | 0x1eu;
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_managed_borrow(uint32_t, syle::hv_mmu &out) noexcept {
            out = syle::hv_mmu(&g_mmu, &kMockMmuOps);
            return syle::hv_status::ok;
        }
        static void mmu_managed_revoke(uint32_t) noexcept {}
        static bool mmu_managed_can_edit(uint32_t) noexcept { return !g_mmu.closed && !g_mmu.failed; }
        static syle::hv_mmu_rc mmu_managed_translate(uint32_t, uint64_t, syle::hv_mmu_map &) noexcept {
            return syle::hv_mmu_rc::miss;
        }
        static uint64_t mmu_managed_root_token(uint32_t) noexcept { return UINT64_C(0x20001e); }
        static bool mmu_managed_accepts_vcpu(uint32_t) noexcept { return !g_mmu.closed && !g_mmu.failed; }
        static syle::hv_status mmu_managed_close(uint32_t) noexcept {
            if (!g_mmu.closed) {
                ++g_mmu.closes;
                if (g_mmu.fail_close)
                    return syle::hv_status::hw_fault;
                g_mmu.closed = true;
            }
            return syle::hv_status::ok;
        }
        static syle::hv_status mmu_managed_release(uint32_t) noexcept {
            return fail_mmu_release ? syle::hv_status::busy : syle::hv_status::ok;
        }

        static syle::hv_status cpu_init(cpu_state &, uint32_t, uint64_t) noexcept {
            return fail_cpu_init ? syle::hv_status::hw_fault : syle::hv_status::ok;
        }
        static syle::hv_status cpu_destroy(cpu_state &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_bind(cpu_state &, uint32_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_unbind(cpu_state &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_get_regs(const cpu_state &, syle::hv_gprs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_regs(cpu_state &, const syle::hv_gprs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_get_sregs(const cpu_state &, syle::hv_sregs &) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status cpu_set_sregs(cpu_state &, const syle::hv_sregs &) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status cpu_get_msr(const cpu_state &, uint32_t, uint64_t &) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status cpu_set_msr(cpu_state &, uint32_t, uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_controls(cpu_state &, const syle::hv_cpu_controls &) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status cpu_inject_event(cpu_state &, const syle::hv_event &) noexcept {
            return syle::hv_status::ok;
        }
        static syle::hv_status cpu_request_irq_window(cpu_state &, bool) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_run(cpu_state &, syle::hv_exit &) noexcept { return syle::hv_status::ok; }
    };

    struct mock_mem_backend {
        uint64_t next_hpa{UINT64_C(0x10000000)};
        bool fail_alloc{};
        vmm::free_rc free_mode{vmm::free_rc::ok};
        unsigned alloc_calls{};
        unsigned free_calls{};
    } g_mem_backend{};

    unsigned g_display_clear_calls{};
    bool g_fail_block_close{};

    constexpr guest_backend kStubGuestBackend{
        [](void *, uint64_t) { return 0; },
        [](void *) { return 0; },
        [](void *) { return 0; },
        [](void *) { return 0; },
        [](void *, uint8_t) { return -SYLE_GUEST_EBUSY; },
        [](void *) { return -SYLE_GUEST_EBUSY; },
        [](void *) { return 0; },
    };

}  // namespace

// Minimal stubs for kernel symbols referenced by krnl_bridge_assemble / krnl_bridge_release_all.
namespace krnl::mem {
    uint64_t used() noexcept { return 0u; }
    page alloc() noexcept { return {}; }
    bool free(hpa) noexcept { return true; }
    krnl::ptr<std::byte> view(hpa) noexcept { return {}; }
    namespace pgt {
        bool is_wb(hpa) noexcept { return true; }
    }  // namespace pgt
}  // namespace krnl::mem

extern "C" void log_text(const char *) {}
extern "C" void log_hex(uint64_t) {}
extern "C" bool host_block_close(struct host_block_binding *) { return !g_fail_block_close; }
extern "C" bool host_block_bind_or_probe_ata(struct host_block_binding *) { return false; }
extern "C" bool vrt_init(struct vrt *, struct vro_io, const uint8_t *, size_t) { return false; }
extern "C" bool vrt_init_rw(struct vrt *, struct vro_io, struct vro_block_ops) { return false; }

namespace krnl::cpu::tmr {
    uint64_t origin() noexcept { return 0u; }
    uint64_t tsc_khz() noexcept { return 1000000u; }
}  // namespace krnl::cpu::tmr

namespace syle::mach::detail_rt {
    void log_text(const char *) noexcept {}
    void log_hex(uint64_t) noexcept {}
    void zero_page(void *p) noexcept { std::memset(p, 0, 4096u); }
    unsigned detect_phys_addr_bits() noexcept { return 48u; }
    bool krnl_drain_all_aps() noexcept { return true; }
    bool drain_step_workers(bool (*fn)() noexcept) noexcept { return fn ? fn() : true; }
    bool krnl_revoke_guest_pci_devices(umach_kernel_runtime &) noexcept { return true; }
    bool krnl_assign_guest_pci_devices(umach_kernel_runtime &) noexcept { return true; }
    bool krnl_retry_guest_pages(umach_kernel_runtime &) noexcept { return true; }
    void krnl_display_clear_host(umach_kernel_runtime &) noexcept { ++g_display_clear_calls; }
    void krnl_scan_and_register_pci(umach_kernel_runtime &) noexcept {}
    void krnl_mem_on_unbind(void *) noexcept {}
    void krnl_mem_on_destroy(void *) noexcept {}
    bool krnl_host_alloc_page(void *, uint64_t &, void *&) noexcept { return false; }
    void krnl_host_free_page(void *, uint64_t, void *) noexcept {}
    bool krnl_host_try_free_page(void *, uint64_t, void *) noexcept { return true; }
    uint64_t krnl_host_now_ns(void *) noexcept { return 0u; }
    uint64_t krnl_host_tsc_khz(void *) noexcept { return 1000000u; }
    uint32_t krnl_current_pcpu(void *) noexcept { return 0u; }
    uint32_t krnl_pcpu_count(void *) noexcept { return 1u; }
    bool krnl_broadcast_invept(void *, uint16_t, uint64_t) noexcept { return true; }
    bool krnl_kick_pcpu(void *, uint32_t) noexcept { return true; }
    smp_call_status krnl_call_on_pcpu(void *, uint32_t, bool (*)(void *) noexcept, void *, uint64_t) noexcept {
        return smp_call_status::ok;
    }
    bool krnl_is_call_retired(void *, uint32_t, uint64_t) noexcept { return true; }
    bool krnl_host_has_iommu() noexcept { return false; }
    stage2_table_ops stage2_pages::tables() noexcept { return {}; }
    const dev_ops &krnl_uart_ops() noexcept {
        static constexpr dev_ops ops{
            .pio = [](void *, uint16_t, uint8_t, bool, uint64_t &) noexcept { return true; },
        };
        return ops;
    }
    const dev_ops &krnl_pci_cfg_ops() noexcept { static constexpr dev_ops ops{}; return ops; }
    const dev_ops &krnl_pci_cfg_data_ops() noexcept { static constexpr dev_ops ops{}; return ops; }
    const dev_ops &krnl_virtio_blk_ops() noexcept { static constexpr dev_ops ops{}; return ops; }
    const dev_ops &krnl_fwcfg_ops() noexcept { static constexpr dev_ops ops{}; return ops; }
    const dev_ops &krnl_display_ops() noexcept { static constexpr dev_ops ops{}; return ops; }
    struct vro_io krnl_vrt_io_ops(umach_kernel_runtime &) noexcept { return {}; }
    bool krnl_clock_sample(void *, uint64_t &, uint64_t &) noexcept { return true; }
    bool krnl_guest_gva_read(void *, uint64_t, void *, uint64_t, const hv_sregs &) noexcept { return false; }
    bool krnl_guest_gva_write(void *, uint64_t, const void *, uint64_t, const hv_sregs &) noexcept { return false; }
    bool krnl_guest_gva_prepare_write(void *, uint64_t, uint64_t, const hv_sregs &, vcpu::write_span &) noexcept {
        return false;
    }
    bool build_minimal_smp_fwcfg(umach_kernel_runtime &, uint32_t) noexcept { return true; }

    const ::vmm::mem_backend_ops &krnl_mem_backend_ops() noexcept {
        static constexpr ::vmm::mem_backend_ops ops{
            [](void *, uint64_t, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept -> bool {
                ++g_mem_backend.alloc_calls;
                if (g_mem_backend.fail_alloc)
                    return false;
                out = {g_mem_backend.next_hpa, sz, nullptr};
                g_mem_backend.next_hpa += sz;
                return true;
            },
            [](void *, uint64_t, const syle::hv_phys_ext &) noexcept -> ::vmm::free_rc {
                ++g_mem_backend.free_calls;
                return g_mem_backend.free_mode;
            },
        };
        return ops;
    }

    ::vmm::dev_backend_ops krnl_dev_backend_ops() noexcept {
        return {
            [](void *, uint64_t, uint16_t, uint8_t, uint16_t &) noexcept { return true; },
            [](void *, uint64_t, uint16_t, uint8_t) noexcept { return ::vmm::free_rc::ok; },
        };
    }

    stage2_control_ops krnl_stage2_control_ops(umach_kernel_runtime &) noexcept {
        return {
            nullptr,
            [](void *) noexcept { return true; },
            [](void *, uint64_t) noexcept { return true; },
            [](void *) noexcept { return true; },
            [](void *) noexcept { return true; },
        };
    }

    const hv_instance_service &krnl_mem_service() noexcept {
        static constexpr hv_instance_service svc{
            [](void *) -> int { return 0; },
        };
        return svc;
    }
}  // namespace syle::mach::detail_rt

int main() {
    auto &ctrl = vmm::management();
    auto *slot = ctrl.register_slot(0u, &kStubGuestBackend, nullptr, nullptr, nullptr);
    assert(slot != nullptr);
    syle::host_ops hops{};
    assert(slot->arch().init_backend<mock_hv_backend>(hops) == syle::hv_status::ok);

    auto &rt = syle::mach::detail_rt::ensure_runtime(0u);
    rt.manager = slot;

    // 1. krnl_bridge_assemble: low_grant allocation failure must call krnl_bridge_release_all(&rt)
    //    and roll back Stage-2 cleanly.
    {
        g_mmu = {};
        g_mem_backend = {};
        g_mem_backend.fail_alloc = true;
        assert(!syle::mach::krnl_bridge_assemble(&rt, 4096u, 1u, syle::mach::acpi::min));
        assert(rt.manager->memory() == nullptr);
        assert(!rt.slat_held && !rt.slat_ready);
        assert(rt.assembly.empty() && g_mmu.closes >= 1u);

        // If Stage-2 close fails during low_grant rollback, Stage-2 stays quarantined until retry succeeds.
        g_mmu = {};
        g_mmu.fail_close = true;
        assert(!syle::mach::krnl_bridge_assemble(&rt, 4096u, 1u, syle::mach::acpi::min));
        assert(rt.slat_held && !g_mmu.closed);
        g_mmu.fail_close = false;
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(!rt.slat_held && !rt.slat_ready && rt.manager->memory() == nullptr && g_mmu.closed);
        g_mem_backend.fail_alloc = false;
    }

    // 2. krnl_bridge_release_all: try_close_all() failure must preserve staged fw_cfg/PIO, ACPI/SMP flags,
    //    perf, and ramfb display state until retry succeeds.
    {
        g_mmu = {};
        g_display_clear_calls = 0u;
        struct flaky_dev {
            bool fail_close{true};
            unsigned closes{};
        } fdev{};
        syle::dev_ops fops{};
        fops.try_close = [](void *c) noexcept -> bool {
            auto &d = *static_cast<flaky_dev *>(c);
            ++d.closes;
            return !d.fail_close;
        };
        assert(rt.manager->guest_vm().dev_bus().register_device(&fdev, &fops));
        rt.display_mmio_registered = true;
        rt.fw_cfg_stage_active = true;
        rt.fw_cfg_faulted = true;
        rt.full_pc_acpi = true;
        rt.fw_cfg_acpi_ready = true;
        rt.fw_cfg_smp_ready = true;
        rt.fw_cfg_acpi_tables_size = 128u;
        rt.ramfb_active = true;
        rt.ramfb_addr = UINT64_C(0xdead0000);

        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 1u);
        assert(rt.fw_cfg_stage_active && rt.fw_cfg_faulted);
        assert(rt.full_pc_acpi && rt.fw_cfg_acpi_ready && rt.fw_cfg_smp_ready);
        assert(rt.fw_cfg_acpi_tables_size == 128u);
        assert(rt.ramfb_active && rt.ramfb_addr == UINT64_C(0xdead0000));
        assert(g_display_clear_calls == 0u);

        fdev.fail_close = false;
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 2u);
        assert(!rt.fw_cfg_stage_active && !rt.fw_cfg_faulted);
        assert(!rt.full_pc_acpi && !rt.fw_cfg_acpi_ready && !rt.fw_cfg_smp_ready);
        assert(rt.fw_cfg_acpi_tables_size == 0u);
        assert(!rt.ramfb_active && rt.ramfb_addr == 0u);
        assert(g_display_clear_calls == 1u);
    }

    // 3. krnl_bridge_release_all: first mem->unmap failure immediately cuts to mem->try_close()
    //    without issuing further segmented unmaps; full fail -> quarantine -> out-of-order retry -> re-create.
    {
        g_mmu = {};
        g_mem_backend = {};
        assert(syle::mach::ensure_stage2_attached(rt));
        auto *mem = rt.manager->memory();
        assert(mem != nullptr);

        // Allocate & map 4 segments: low, high, fw, vars into rt.assembly.
        rt.assembly.vm_id = rt.vm_id();
        rt.assembly.low_ram_sz = 4096u;
        rt.assembly.high_ram_base = UINT64_C(0x100000000);
        rt.assembly.high_ram_sz = 4096u;
        assert(rt.manager->alloc_mem(4096u, 0u, rt.assembly.low_grant));
        assert(rt.manager->authorize_mem(rt.assembly.low_grant, 0u, 7u, 6u));
        rt.assembly.low_authorized = true;
        assert(mem->map_ram(0u, rt.assembly.low_grant.ext, 7u, 6u, true));
        rt.assembly.low_mapped = true;

        assert(rt.manager->alloc_mem(4096u, 0u, rt.assembly.high_grant));
        assert(rt.manager->authorize_mem(rt.assembly.high_grant, UINT64_C(0x100000000), 7u, 6u));
        rt.assembly.high_authorized = true;
        assert(mem->map_ram(UINT64_C(0x100000000), rt.assembly.high_grant.ext, 7u, 6u, true));
        rt.assembly.high_mapped = true;

        rt.assembly.fw_gpa = UINT64_C(0xfffff000);
        rt.assembly.fw_sz = 4096u;
        assert(rt.manager->alloc_mem(4096u, 0u, rt.assembly.fw_grant));
        assert(rt.manager->authorize_mem(rt.assembly.fw_grant, rt.assembly.fw_gpa, 5u, 6u));
        rt.assembly.fw_authorized = true;
        assert(mem->map_ram(rt.assembly.fw_gpa, rt.assembly.fw_grant.ext, 5u, 6u, true));
        rt.assembly.fw_mapped = true;

        rt.assembly.vars_gpa = UINT64_C(0xffffe000);
        rt.assembly.vars_sz = 4096u;
        assert(rt.manager->alloc_mem(4096u, 0u, rt.assembly.vars_grant));
        assert(rt.manager->authorize_mem(rt.assembly.vars_grant, rt.assembly.vars_gpa, 3u, 6u));
        rt.assembly.vars_authorized = true;
        assert(mem->map_ram(rt.assembly.vars_gpa, rt.assembly.vars_grant.ext, 3u, 6u, true));
        rt.assembly.vars_mapped = true;

        // Inject first unmap failure + try_close failure -> must cut immediately after 1 unmap call.
        g_mmu.fail_unmap = true;
        g_mmu.fail_close = true;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(g_mmu.unmaps == 1u);   // Only vars_gpa attempted; fw/high/low NOT unmapped!
        assert(g_mmu.closes == 1u);   // Immediately cut into mem->try_close()
        assert(rt.assembly.vars_mapped && rt.assembly.fw_mapped && rt.assembly.high_mapped && rt.assembly.low_mapped);
        assert(rt.slat_held && g_mem_backend.free_calls == 0u);  // No RAM freed while Stage-2 open!

        // Out-of-order retry step 1: unblock try_close while RAM free returns retry -> Stage-2 closes,
        // mapped flags clear, grants enter quota quarantine.
        g_mmu.fail_close = false;
        g_mem_backend.free_mode = vmm::free_rc::retry;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(g_mmu.unmaps == 1u);   // Already failed -> skipped segmented unmaps
        assert(!rt.assembly.vars_mapped && !rt.assembly.fw_mapped && !rt.assembly.high_mapped && !rt.assembly.low_mapped);
        assert(!rt.slat_held && !rt.slat_ready && rt.manager->memory() == nullptr);
        assert(rt.manager->has_retained_mem());

        // Out-of-order retry step 2: unblock RAM free -> reap clears all retained grants.
        g_mem_backend.free_mode = vmm::free_rc::ok;
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(!rt.manager->has_retained_mem());
        assert(rt.assembly.empty());

        // Full-capacity re-create after recovery succeeds and releases cleanly.
        g_mmu = {};
        assert(syle::mach::ensure_stage2_attached(rt));
        rt.assembly.vm_id = rt.vm_id();
        rt.assembly.low_ram_sz = 4096u;
        assert(rt.manager->alloc_mem(4096u, 0u, rt.assembly.low_grant));
        assert(rt.manager->authorize_mem(rt.assembly.low_grant, 0u, 7u, 6u));
        rt.assembly.low_authorized = true;
        assert(rt.manager->memory()->map_ram(0u, rt.assembly.low_grant.ext, 7u, 6u, true));
        rt.assembly.low_mapped = true;
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(!rt.slat_held && !rt.slat_ready && rt.assembly.empty());
    }

    // 4. Full krnl_bridge_assemble -> krnl_bridge_release_all lifecycle (AGENTS.md §3 phase invariants):
    //    - non-owning bus (flaky_dev) & host_block_close failures mark teardown failed and preserve
    //      host staged/display state WITHOUT blocking independent vmem unmap/close, Stage-2 domain
    //      termination, or RAM grant try_free/reap;
    //    - dependent Stage-2 domain close failure (fail_mmu_release) keeps rt.slat_held == true and
    //      strictly blocks RAM grant try_free (free_calls == 0);
    //    - receipt stays non-empty until both quota and bus/firmware cleanup complete, and full
    //      recovery allows clean re-assembly.
    assert(ctrl.group_enable() == 0);
    {
        const int64_t h = ctrl.group_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0);
        g_mmu = {};
        g_mem_backend = {};
        g_display_clear_calls = 0u;
        g_fail_block_close = false;
        mock_hv_backend::fail_cpu_init = false;
        mock_hv_backend::fail_mmu_release = false;

        assert(syle::mach::krnl_bridge_assemble(&rt, 4096u * 4u, 1u, syle::mach::acpi::min));
        assert(!rt.assembly.empty() && rt.assembly.close_devs_on_teardown && rt.assembly.firmware.active());
        assert(rt.uart_registered && rt.pc_fw_registered && rt.vcpu_count == 1u && rt.hwcpu_count == 1u);
        assert(rt.slat_held && rt.slat_ready && rt.manager->memory() != nullptr);

        struct flaky_dev {
            bool fail_close{true};
            unsigned closes{};
        } fdev{};
        syle::dev_ops fops{};
        fops.try_close = [](void *c) noexcept -> bool {
            auto &d = *static_cast<flaky_dev *>(c);
            ++d.closes;
            return !d.fail_close;
        };
        assert(rt.manager->guest_vm().dev_bus().register_device(&fdev, &fops));
        rt.fw_cfg_stage_active = true;
        rt.ramfb_active = true;
        rt.ramfb_addr = UINT64_C(0xbeef0000);

        // Step A: bus + host_block_close + host Stage-2 domain close all fail simultaneously.
        // - Phase 2 drains vCPUs/hwcpus;
        // - bus failure preserves host staged/display state & close_devs_on_teardown;
        // - independent vmem unmap/close & detach_memory STILL proceed despite bus + block failure;
        // - dependent rt.root->close() failure retains rt.slat_held == true and strictly blocks RAM free!
        g_fail_block_close = true;
        mock_hv_backend::fail_mmu_release = true;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 1u && rt.vcpu_count == 0u && rt.hwcpu_count == 0u);
        assert(!rt.assembly.firmware.active() && rt.assembly.close_devs_on_teardown && !rt.assembly.empty());
        assert(rt.fw_cfg_stage_active && rt.ramfb_active && rt.ramfb_addr == UINT64_C(0xbeef0000));
        assert(g_display_clear_calls == 0u);
        assert(g_mmu.closed && rt.assembly.mem_unmapped() && rt.manager->memory() == nullptr && !rt.slat_ready);
        assert(rt.slat_held && g_mem_backend.free_calls == 0u && rt.assembly.low_grant.id != 0u);

        // Step B: unblock host Stage-2 domain close while bus + host_block_close STILL fail,
        // and inject quota free_rc::retry.
        // - Domain closes independently of bus/block;
        // - RAM grant try_free runs strictly AFTER !slat_held && !slat_ready and enters quarantine;
        // - Host staged/display state remains preserved while bus is unclosed.
        mock_hv_backend::fail_mmu_release = false;
        g_mem_backend.free_mode = vmm::free_rc::retry;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 2u && rt.assembly.close_devs_on_teardown && !rt.assembly.empty());
        assert(rt.fw_cfg_stage_active && rt.ramfb_active && g_display_clear_calls == 0u);
        assert(!rt.slat_held && !rt.slat_ready && rt.manager->memory() == nullptr);
        assert(g_mem_backend.free_calls >= 1u && rt.manager->has_retained_mem() && rt.assembly.low_grant.id == 0u);

        // Step C: unblock quota reap while bus + host_block_close STILL fail.
        // - Quota quarantine reaps cleanly independently of bus/block;
        // - Receipt stays non-empty (close_devs_on_teardown == true) and host device state stays preserved.
        g_mem_backend.free_mode = vmm::free_rc::ok;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 3u && !rt.manager->has_retained_mem());
        assert(!rt.assembly.empty() && rt.assembly.close_devs_on_teardown);
        assert(rt.fw_cfg_stage_active && rt.ramfb_active && g_display_clear_calls == 0u);

        // Step D: unblock bus while host_block_close STILL fails.
        // - Bus closes, host device/display state clears, and receipt becomes empty;
        // - Overall teardown still returns false until independent host_block_close recovers.
        fdev.fail_close = false;
        assert(!syle::mach::krnl_bridge_release_all(&rt));
        assert(fdev.closes == 4u && !rt.assembly.close_devs_on_teardown && rt.assembly.empty());
        assert(!rt.uart_registered && !rt.pc_fw_registered && !rt.fw_cfg_stage_active && !rt.ramfb_active);
        assert(g_display_clear_calls == 1u);

        // Step E: unblock host_block_close -> teardown completes and allows clean re-assembly.
        g_fail_block_close = false;
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(ctrl.group_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0u) == 0);

        const int64_t h2 = ctrl.group_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0);
        assert(syle::mach::krnl_bridge_assemble(&rt, 4096u * 4u, 1u, syle::mach::acpi::min));
        assert(syle::mach::krnl_bridge_release_all(&rt));
        assert(ctrl.group_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h2), 0u) == 0);
        assert(rt.assembly.empty() && !rt.slat_held && !rt.slat_ready && !rt.manager->has_retained_mem());
    }

    // 5. Mid-assembly rollback after rt.manager->assemble() succeeds (create_vp failure):
    //    must tear down assembly receipt, firmware stubs, host devices, Stage-2, and RAM cleanly.
    {
        const int64_t h3 = ctrl.group_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h3 > 0);
        g_mmu = {};
        g_mem_backend = {};
        mock_hv_backend::fail_cpu_init = true;
        assert(!syle::mach::krnl_bridge_assemble(&rt, 4096u * 4u, 1u, syle::mach::acpi::min));
        mock_hv_backend::fail_cpu_init = false;
        assert(ctrl.group_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h3), 0u) == 0);
        assert(rt.assembly.empty() && !rt.uart_registered && !rt.pc_fw_registered);
        assert(rt.vcpu_count == 0u && rt.hwcpu_count == 0u);
        assert(!rt.slat_held && !rt.slat_ready && rt.manager->memory() == nullptr);
        assert(rt.manager->bus_devs().empty() && g_mem_backend.free_calls == 1u && !rt.manager->has_retained_mem());
    }

    assert(ctrl.group_disable() == 0);
    assert(slot->arch().shutdown_backend() == syle::hv_status::ok);
    std::puts("host_mach_rollback (low_grant rollback + bus quarantine + unmap->try_close + full lifecycle): PASS");
    return 0;
}
