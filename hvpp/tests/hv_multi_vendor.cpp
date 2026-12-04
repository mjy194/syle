#include <cassert>
#include <cstdio>

#include "../hv/hv.hpp"
#include "../hv/native/cache_ops.hpp"
#include "../hv/nested_ops.h"
#include "../hv/passthrough.hpp"
#include "../hv/svm/svm_backend.hpp"
#include <cstring>
#include "../hv/vmx/nested/vmx_nested_engine.h"
#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/exit_dispatch.hpp"

namespace {

    struct mock_lane_state {
            uint32_t last_field{};
            uint64_t last_written{};
            uint64_t inv_mask{};
            uint64_t inv_root{};
            uint64_t cache_mask{};
            uint32_t entered_lane{UINT32_MAX};
    };

    void test_backend_field_translation_and_smp_lanes() {
        const auto &vmx = syle::vmx_backend_ops();
        const auto &svm = syle::svm_backend_ops();

        assert(vmx.vendor == syle::hv_vendor::intel_vmx);
        assert(svm.vendor == syle::hv_vendor::amd_svm);

        // Verify Intel VMCS encoding vs AMD VMCB offset translation for same logical field
        uint32_t vmx_rip = 0, svm_rip = 0;
        assert(vmx.encode_field(SYLE_HW_GUEST_RIP, vmx_rip) && vmx_rip == 0x681eu);
        assert(svm.encode_field(SYLE_HW_GUEST_RIP, svm_rip) && svm_rip == SYLE_VMCB_RIP);
        assert(vmx.decode_field(vmx_rip) == SYLE_HW_GUEST_RIP);
        assert(svm.decode_field(svm_rip) == SYLE_HW_GUEST_RIP);

        // Bind backend to syle::hv (idempotent for same backend, rejects conflicting backend)
        syle::hv hypervisor;
        assert(hypervisor.vendor() == syle::hv_vendor::unknown);
        assert(hypervisor.bind_backend(&vmx));
        assert(hypervisor.bind_backend(&vmx));
        assert(!hypervisor.bind_backend(&svm));
        assert(hypervisor.vendor() == syle::hv_vendor::intel_vmx);

        // Drive vendor-neutral host_lane_pool::read_field / write_field / SMP ops through both backends
        mock_lane_state st{};
        syle::host_lane_ops ops{};
        ops.ctx = &st;
        ops.read = [](void *raw, syle::host_lane_id, uint32_t field, uint64_t *out) noexcept {
            auto &s = *static_cast<mock_lane_state *>(raw);
            s.last_field = field;
            *out = 0xdeadbeefULL ^ field;
            return true;
        };
        ops.write = [](void *raw, syle::host_lane_id, uint32_t field, uint64_t val) noexcept {
            auto &s = *static_cast<mock_lane_state *>(raw);
            s.last_field = field;
            s.last_written = val;
            return true;
        };
        ops.invalidate_stage2 = [](void *raw, uint64_t mask, uint64_t root, bool) noexcept {
            auto &s = *static_cast<mock_lane_state *>(raw);
            s.inv_mask = mask;
            s.inv_root = root;
            return true;
        };
        ops.cache_rendezvous = [](void *raw, uint64_t mask) noexcept {
            static_cast<mock_lane_state *>(raw)->cache_mask = mask;
            return true;
        };
        ops.enter_lane = [](void *raw, syle::host_lane_id lane, void *) noexcept {
            static_cast<mock_lane_state *>(raw)->entered_lane = lane;
            return true;
        };

        assert(hypervisor.lanes().bind(4, ops));
        uint64_t val = 0;
        assert(hypervisor.lanes().read_field(1, SYLE_HW_GUEST_RIP, vmx, val));
        assert(st.last_field == 0x681eu && val == (0xdeadbeefULL ^ 0x681eu));
        assert(hypervisor.lanes().write_field(2, SYLE_HW_GUEST_RSP, svm, 0x7000ULL));
        assert(st.last_field == SYLE_VMCB_RSP && st.last_written == 0x7000ULL);

        assert(hypervisor.lanes().invalidate_stage2(0xfULL, 0x20000ULL, false));
        assert(st.inv_mask == 0xfULL && st.inv_root == 0x20000ULL);
        assert(hypervisor.lanes().cache_rendezvous(0x5ULL) && st.cache_mask == 0x5ULL);
        assert(hypervisor.lanes().enter_lane(3, nullptr) && st.entered_lane == 3u);

        syle::hv_native::lfence();
        syle::hv_native::mfence();
        syle::hv_native::pause();
    }

    void test_passthrough_and_iommu_fail_closed() {
        struct pt_mock {
                unsigned binds{}, unbinds{}, irqs{}, maps{}, unmaps{}, flushes{};
                bool fail_unbind{};
        } m{};

        syle::passthrough_hw_ops hw{};
        hw.ctx = &m;
        hw.bind_irq = [](void *raw, uint16_t, uint32_t) noexcept {
            ++static_cast<pt_mock *>(raw)->binds;
            return true;
        };
        hw.unbind_irq = [](void *raw, uint16_t, uint32_t) noexcept {
            auto &s = *static_cast<pt_mock *>(raw);
            ++s.unbinds;
            return !s.fail_unbind;
        };
        hw.service_irq = [](void *raw, uint16_t, uint32_t) noexcept {
            ++static_cast<pt_mock *>(raw)->irqs;
            return true;
        };

        syle::iommu_ops iommu{};
        iommu.ctx = &m;
        iommu.map_dma = [](void *raw, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept {
            ++static_cast<pt_mock *>(raw)->maps;
            return true;
        };
        iommu.unmap_dma = [](void *raw, uint16_t, uint64_t, uint64_t) noexcept {
            ++static_cast<pt_mock *>(raw)->unmaps;
            return true;
        };
        iommu.flush_iotlb = [](void *raw, uint16_t) noexcept {
            ++static_cast<pt_mock *>(raw)->flushes;
            return true;
        };

        syle::passthrough_device dev;
        assert(dev.attach(0x0018u, 11u, hw, &iommu));
        assert(!dev.attach(0x0018u, 11u, hw, &iommu));  // double attach rejected
        assert(dev.map_dma(0x100000ULL, 0x200000ULL, 4096, 3) && m.maps == 1 && m.flushes == 1);
        assert(dev.service_irq() && m.irqs == 1);
        assert(dev.unmap_dma(0x100000ULL, 4096) && m.unmaps == 1 && m.flushes == 2);

        // Fail-closed detach retains ownership until retry succeeds
        m.fail_unbind = true;
        assert(!dev.detach() && dev.attached() && dev.failed());
        assert(!dev.service_irq());
        m.fail_unbind = false;
        assert(dev.detach() && !dev.attached() && !dev.failed());
    }

    void test_stage2_mmu_ept_wrapper() {
        syle::ept tables;
        syle::stage2_mmu mmu = syle::make_ept_stage2_mmu(tables);
        assert(mmu.bound() && mmu.closed() && !mmu.ready() && mmu.root_pointer() == 0);
    }

}  // namespace


    void test_vmx_nested_engine_and_exit_dispatch() {
        assert(syle::vmx_backend_ops().supports_nested);
        assert(!syle::svm_backend_ops().supports_nested);

        // Pure MSR support & capability synthesis
        assert(vmx_nested_msr_supported(0x480u));
        assert(vmx_nested_msr_supported(0x492u));
        assert(vmx_nested_msr_supported(0x1d9u));
        assert(vmx_nested_msr_supported(0x277u));
        assert(!vmx_nested_msr_supported(0x493u));

        vmx_nested_caps_config cfg{};
        cfg.windows_profile = true;
        cfg.pmu_available = true;
        cfg.secondary_tsc_scaling = true;
        cfg.vmx_timer_enabled = true;
        cfg.timer_shift = SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT;
        cfg.extra_cr4 = 0x40000u;

        uint64_t val = 0;
        assert(vmx_nested_capability_msr(0x480u, &cfg, &val));
        assert((val & 0xffffffffULL) == NVMX_REVISION);
        assert((val & (UINT64_C(1) << 55)) != 0);
        assert(vmx_nested_capability_msr(0x485u, &cfg, &val) && val == 4u);
        assert(vmx_nested_capability_msr(0x48bu, &cfg, &val));
        assert((val & (UINT64_C(1) << 37)) != 0);
        assert((val & (UINT64_C(1) << 39)) != 0);
        assert(!vmx_nested_capability_msr(0x499u, &cfg, &val));

        // Cleared VMCS12 persistence & parked lookup
        uint8_t fake_page[4096]{};
        auto read_ram = [](void *ctx, uint64_t gpa, void *out, size_t len) -> bool {
            if (gpa + len > 4096u)
                return false;
            std::memcpy(out, static_cast<const uint8_t *>(ctx) + gpa, len);
            return true;
        };
        auto write_ram = [](void *ctx, uint64_t gpa, const void *src, size_t len) -> bool {
            if (gpa + len > 4096u)
                return false;
            std::memcpy(static_cast<uint8_t *>(ctx) + gpa, src, len);
            return true;
        };
        uint64_t fields[NVMX_FIELDS]{};
        fields[0] = 0x12345678ULL;
        assert(vmx_nested_save_cleared_region(0, fields, fake_page, write_ram));
        nvmx vmcs{};
        vmcs.root = true;
        vmcs.on_region = 0x10000ULL;
        vmcs.vmcs_region = NVMX_NONE;
        vmcs.current = NVMX_NONE;
        assert(vmx_nested_bind_cleared_region(&vmcs, 0, false, fake_page, read_ram));
        assert(vmcs.fields[0] == 0x12345678ULL);

        nvmx parked[2]{};
        parked[1].active = true;
        parked[1].current = 0x20000ULL;
        assert(vmx_nested_find_parked(parked, 2, 0x20000ULL) == &parked[1]);
        assert(vmx_nested_find_parked(parked, 2, 0x30000ULL) == nullptr);

        // End-to-end vmx_nested_engine -> syle_nested_ops -> exit_dispatcher::bind_nested
        struct mock_nested_rt {
                unsigned insns{}, msrs{}, slices{}, quiesces{}, releases{};
                bool return_not_handled{};
                bool fail_insn{};
        } rt{};

        vmx_nested_host_hooks hooks{};
        hooks.ctx = &rt;
        hooks.handle_insn = [](void *raw, uint32_t, uint32_t, uint64_t, uint32_t, uint64_t,
                               uint64_t) -> syle_nested_status {
            auto &r = *static_cast<mock_nested_rt *>(raw);
            ++r.insns;
            if (r.fail_insn)
                return SYLE_NESTED_FAULT;
            return r.return_not_handled ? SYLE_NESTED_NOT_HANDLED : SYLE_NESTED_CONTINUE;
        };
        hooks.handle_msr = [](void *raw, uint32_t, uint32_t msr, bool write, uint64_t *out) -> syle_nested_status {
            auto &r = *static_cast<mock_nested_rt *>(raw);
            ++r.msrs;
            if (write)
                return SYLE_NESTED_FAULT;
            *out = 0xabcd0000ULL | msr;
            return SYLE_NESTED_CONTINUE;
        };
        hooks.enter_l2_slice = [](void *raw, uint32_t, uint64_t budget, uint64_t *consumed) -> syle_nested_status {
            auto &r = *static_cast<mock_nested_rt *>(raw);
            ++r.slices;
            if (consumed)
                *consumed = budget;
            return SYLE_NESTED_YIELD;
        };
        hooks.quiesce = [](void *raw) -> bool {
            ++static_cast<mock_nested_rt *>(raw)->quiesces;
            return true;
        };
        hooks.release = [](void *raw) -> bool {
            ++static_cast<mock_nested_rt *>(raw)->releases;
            return true;
        };

        vmx_nested_engine engine{};
        syle_nested_ops nops{};
        assert(vmx_nested_engine_bind(&engine, &hooks, &nops));

        unsigned fallback_vmx_hits = 0;
        vm_exit_handlers handlers{};
        handlers.ctx = &fallback_vmx_hits;
        handlers.on_vmx_instruction = [](void *raw, const vm_exit_info *) -> vm_exit_action {
            ++*static_cast<unsigned *>(raw);
            return VM_EXIT_CONTINUE;
        };

        syle::exit_dispatcher disp;
        assert(disp.bind(handlers));
        assert(disp.bind_nested(nops));
        assert(disp.bind_nested(nops));  // idempotent
        assert(disp.nested_bound());

        vm_exit_info info{};
        info.reason = 23u;  // VMREAD
        info.rip = 0x1000u;
        info.insn_len = 3u;
        info.owner_cpu = 0u;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE);
        assert(rt.insns == 1u && fallback_vmx_hits == 0u);

        // SYLE_NESTED_NOT_HANDLED falls through to on_vmx_instruction
        rt.return_not_handled = true;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE);
        assert(rt.insns == 2u && fallback_vmx_hits == 1u);
        rt.return_not_handled = false;

        // MSR & L2 slice routing
        uint64_t msr_val = 0, consumed = 0;
        assert(disp.dispatch_nested_msr(0, 0x480u, false, msr_val) == SYLE_NESTED_CONTINUE);
        assert(msr_val == 0xabcd0480ULL && rt.msrs == 1u);
        assert(disp.dispatch_nested_msr(0, 0x1234u, false, msr_val) == SYLE_NESTED_NOT_HANDLED);
        assert(disp.enter_nested_slice(0, 5u, consumed) == SYLE_NESTED_YIELD && consumed == 5u && rt.slices == 1u);

        // Quiesce fails closed on subsequent nested instruction exits
        assert(disp.quiesce_nested() && rt.quiesces == 1u);
        assert(disp.dispatch(info) == VM_EXIT_FAULT);
        assert(disp.release_nested() && !disp.nested_bound() && rt.releases == 1u);
    }

int main() {
    test_backend_field_translation_and_smp_lanes();
    test_passthrough_and_iommu_fail_closed();
    test_stage2_mmu_ept_wrapper();
    test_vmx_nested_engine_and_exit_dispatch();
    std::puts("HV multi-vendor (Intel VMX / AMD SVM), SMP lanes, stage2_mmu, and passthrough/IOMMU PASS");
    return 0;
}
