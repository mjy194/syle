#include "../hv/vmx/nested/vmx_nested_runtime.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "../hv/hv.hpp"
#include "../hv/hvcpu.hpp"
#include "../hv/native/cache_ops.hpp"
#include "../hv/svm/svm_backend.hpp"
#include "../hv/svm/svm_nested_engine.hpp"
#include "../hv/vmx/nested/vmx_nested_engine.h"
#include "../hv/vmx/nested/vmx_nested_insn.h"
#include "../hv/vmx/nested/vmx_nested_glue.h"
#include "../hv/vmx/nested/vmx_nested_parallel.h"
#include "../hv/vmx/nested/vmx_nested_shadow_ept.h"
#include "../hv/vmx/nested/vmx_nested_vmcs_state.h"
#include "../hv/vmx/vmx_backend.hpp"
#include "../../include/syle/guest_control.h"
#include "../../hv/uefi_platform_abi.h"
#include "../hv/abi/page_allocator.h"
#include "../hv/abi/retire.h"
#include "../vm/devices/acpi_tables.h"
#include "../vm/devices/firmware_fwcfg.h"
#include "../vm/vm_profile.h"
#include "../vm/vcpu/lapic_register.h"
#include "../vm/l1_latency_monitor.h"
#include "../vm/exit_dispatch.h"
#include "../vm/devices/platform_chipset.hpp"
#include "../vm/vcpu/irq_router.hpp"

void test_umach_api();

struct mock_nested_execution : vmx_nested_glue {
    unsigned *steps{};
    const nvmx *vmcs{};
    const uint64_t *rip{};
};
void vmx_nested_glue_drop_cpu(const vmx_nested_glue *g) {
    const auto &m = *static_cast<const mock_nested_execution *>(g);
    assert(!m.vmcs->root && *m.rip == 0x4006u && (*m.steps)++ == 0u);
}
void vmx_nested_glue_drop_ept(const vmx_nested_glue *g) {
    const auto &m = *static_cast<const mock_nested_execution *>(g);
    assert(!m.vmcs->root && *m.rip == 0x4006u && (*m.steps)++ == 1u);
}
bool vmx_nested_glue_reflect_host(const vmx_nested_glue *) { assert(false); return false; }
bool vmx_nested_glue_run_entry(const vmx_nested_glue *) { assert(false); return false; }

namespace {

    struct mock_lane_state {
            uint32_t last_field{};
            uint64_t last_written{};
            uint64_t inv_mask{};
            uint64_t inv_root{};
            uint64_t cache_mask{};
            uint32_t entered_lane{UINT32_MAX};
    };

    void test_backend_field_exit_and_smp_lanes() {
        const auto &vmx = syle::vmx_backend_ops();
        const auto &svm = syle::svm_backend_ops();

        assert(vmx.vendor == syle::hv_vendor::intel_vmx && vmx.supports_nested);
        assert(svm.vendor == syle::hv_vendor::amd_svm && svm.supports_nested);

        // Unified exit classification across Intel VMX and AMD SVM
        assert(vmx.classify_exit(10u) == SYLE_HV_EXIT_CPUID);
        assert(svm.classify_exit(SYLE_SVM_EXIT_CPUID) == SYLE_HV_EXIT_CPUID);
        assert(vmx.classify_exit(30u) == SYLE_HV_EXIT_IO);
        assert(svm.classify_exit(SYLE_SVM_EXIT_IOIO) == SYLE_HV_EXIT_IO);
        assert(vmx.classify_exit(48u) == SYLE_HV_EXIT_STAGE2_FAULT);
        assert(svm.classify_exit(SYLE_SVM_EXIT_NPF) == SYLE_HV_EXIT_STAGE2_FAULT);
        assert(vmx.classify_exit(23u) == SYLE_HV_EXIT_VIRT_INSN);
        assert(svm.classify_exit(SYLE_SVM_EXIT_VMRUN) == SYLE_HV_EXIT_VIRT_INSN);
        assert(svm.classify_exit(SYLE_SVM_EXIT_STGI) == SYLE_HV_EXIT_VIRT_INSN);

        // Unified virt-MSR identification
        assert(vmx.is_virt_msr(0x480u) && !vmx.is_virt_msr(SYLE_SVM_MSR_VM_CR));
        assert(svm.is_virt_msr(SYLE_SVM_MSR_VM_CR) && svm.is_virt_msr(SYLE_SVM_MSR_VM_HSAVE_PA));
        assert(!svm.is_virt_msr(0x480u));

        // Field translation for Intel VMCS vs AMD VMCB
        uint32_t vmx_rip = 0, svm_rip = 0;
        assert(vmx.encode_field(SYLE_HW_GUEST_RIP, vmx_rip) && vmx_rip == 0x681eu);
        assert(svm.encode_field(SYLE_HW_GUEST_RIP, svm_rip) && svm_rip == SYLE_VMCB_RIP);
        assert(vmx.decode_field(vmx_rip) == SYLE_HW_GUEST_RIP);
        assert(svm.decode_field(svm_rip) == SYLE_HW_GUEST_RIP);

        // Bind backend to syle::hv
        syle::hv hypervisor;
        assert(hypervisor.vendor() == syle::hv_vendor::unknown);
        assert(hypervisor.bind_backend(&vmx));
        assert(hypervisor.bind_backend(&vmx));
        assert(!hypervisor.bind_backend(&svm));
        assert(hypervisor.vendor() == syle::hv_vendor::intel_vmx);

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

        assert(hypervisor.bind_lanes(4, ops));
        uint64_t val = 0;
        assert(hypervisor.read_lane_field(1, SYLE_HW_GUEST_RIP, vmx, val));
        assert(st.last_field == 0x681eu && val == (0xdeadbeefULL ^ 0x681eu));
        assert(hypervisor.write_lane_field(2, SYLE_HW_GUEST_RSP, svm, 0x7000ULL));
        assert(st.last_field == SYLE_VMCB_RSP && st.last_written == 0x7000ULL);
        assert(hypervisor.invalidate_stage2(0xfULL, 0x20000ULL, false));
        assert(st.inv_mask == 0xfULL && st.inv_root == 0x20000ULL);
        assert(hypervisor.cache_rendezvous(0x5ULL) && st.cache_mask == 0x5ULL);
        assert(hypervisor.enter_lane(3, nullptr) && st.entered_lane == 3u);

        syle::hv_native::lfence();
        syle::hv_native::mfence();
        syle::hv_native::pause();
    }

    void test_vendor_neutral_exit_dispatcher_for_vmx_and_svm() {
        struct counts {
                unsigned cpuid{}, io{}, mmio{}, virt{};
        } c{};
        vm_exit_handlers h{};
        h.ctx = &c;
        h.on_cpuid = [](void *raw, const vm_exit_info *) {
            ++static_cast<counts *>(raw)->cpuid;
            return VM_EXIT_CONTINUE;
        };
        h.on_io = [](void *raw, const vm_exit_info *) {
            ++static_cast<counts *>(raw)->io;
            return VM_EXIT_CONTINUE;
        };
        h.on_mmio = [](void *raw, const vm_exit_info *) {
            ++static_cast<counts *>(raw)->mmio;
            return VM_EXIT_CONTINUE;
        };
        h.on_vmx_instruction = [](void *raw, const vm_exit_info *) {
            ++static_cast<counts *>(raw)->virt;
            return VM_EXIT_CONTINUE;
        };

        // Same VM exit_dispatcher works identically with Intel VMX and AMD SVM backends
        syle::exit_dispatcher disp;
        assert(disp.bind(h, &syle::vmx_backend_ops()));
        vm_exit_info info{};
        info.reason = 10u;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.cpuid == 1u);
        info.reason = 48u;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.mmio == 1u);
        info.reason = 23u;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.virt == 1u);

        disp.reset();
        assert(disp.bind(h, &syle::svm_backend_ops()));
        info.reason = SYLE_SVM_EXIT_CPUID;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.cpuid == 2u);
        info.reason = SYLE_SVM_EXIT_IOIO;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.io == 1u);
        info.reason = SYLE_SVM_EXIT_NPF;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.mmio == 2u);
        info.reason = SYLE_SVM_EXIT_VMRUN;
        assert(disp.dispatch(info) == VM_EXIT_CONTINUE && c.virt == 2u);
    }

    void test_hvcpu_opaque_vmx_and_svm_nested_engines() {
        // 1. Intel VT-x C++20 nested_engine attached directly to hvcpu
        vmx_nested_caps_config cfg{};
        cfg.windows_profile = true;
        cfg.pmu_available = true;
        cfg.secondary_tsc_scaling = true;
        cfg.vmx_timer_enabled = true;
        cfg.timer_shift = SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT;
        uint64_t val = 0;
        assert(syle::vmx::nested_engine::read_capability_msr(0x480u, cfg, val));
        assert((val & 0xffffffffULL) == NVMX_REVISION && (val & (UINT64_C(1) << 55)));
        assert(syle::vmx::nested_engine::read_capability_msr(0x485u, cfg, val) && val == 4u);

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
        assert(syle::vmx::nested_engine::save_cleared_region(0, fields, fake_page, write_ram));
        nvmx vmcs{};
        vmcs.root = true;
        vmcs.on_region = 0x10000ULL;
        vmcs.vmcs_region = NVMX_NONE;
        vmcs.current = NVMX_NONE;
        assert(syle::vmx::nested_engine::bind_cleared_region(vmcs, 0, false, fake_page, read_ram));
        assert(vmcs.fields[0] == 0x12345678ULL);

        struct mock_rt {
                unsigned insns{}, msrs{}, quiesces{}, releases{};
        } rt{};
        vmx_nested_host_hooks hooks{};
        hooks.ctx = &rt;
        hooks.handle_insn = [](void *raw, uint32_t, uint32_t, uint64_t, uint32_t, uint64_t, uint64_t) {
            ++static_cast<mock_rt *>(raw)->insns;
            return SYLE_NESTED_CONTINUE;
        };
        hooks.handle_msr = [](void *raw, uint32_t, uint32_t msr, bool write, uint64_t *out) {
            ++static_cast<mock_rt *>(raw)->msrs;
            if (write)
                return SYLE_NESTED_FAULT;
            *out = 0xabcd0000ULL | msr;
            return SYLE_NESTED_CONTINUE;
        };
        hooks.quiesce = [](void *raw) {
            ++static_cast<mock_rt *>(raw)->quiesces;
            return true;
        };
        hooks.release = [](void *raw) {
            ++static_cast<mock_rt *>(raw)->releases;
            return true;
        };

        syle::vmx::nested_engine vmx_nested;
        assert(vmx_nested.bind(hooks));

        lvs_state dummy_state{};
        syle::hvcpu vcpu(&dummy_state);
        assert(!vcpu.nested_enabled());
        assert(vcpu.bind_nested(vmx_nested.ops()));
        assert(vcpu.nested_enabled());
        assert(vcpu.handle_virt_exit(0, 23u, 0x1000u, 3u, 0u, 0x202u) == SYLE_NESTED_CONTINUE && rt.insns == 1u);
        uint64_t msr_val = 0;
        assert(vcpu.handle_virt_msr(0, 0x480u, false, msr_val) == SYLE_NESTED_CONTINUE && msr_val == 0xabcd0480ULL);
        assert(vcpu.handle_virt_msr(0, 0x1234u, false, msr_val) == SYLE_NESTED_NOT_HANDLED);
        assert(vcpu.quiesce_nested() && rt.quiesces == 1u);
        assert(vcpu.handle_virt_exit(0, 23u, 0x1000u, 3u, 0u, 0x202u) == SYLE_NESTED_FAULT);
        assert(vcpu.release_nested() && !vcpu.nested_enabled() && rt.releases == 1u);

        // 2. AMD SVM C++20 nested_engine attached to the exact same hvcpu interface
        syle::svm::nested_engine svm_nested;
        assert(svm_nested.init(48u));
        assert(vcpu.bind_nested(svm_nested.ops()));
        assert(vcpu.nested_enabled());

        // STGI / CLGI GIF transitions
        assert(svm_nested.gif());
        assert(vcpu.handle_virt_exit(0, SYLE_SVM_EXIT_CLGI, 0x2000u, 3u, 0u, 0x202u) == SYLE_NESTED_CONTINUE);
        assert(!svm_nested.gif());
        assert(vcpu.handle_virt_exit(0, SYLE_SVM_EXIT_STGI, 0x2003u, 3u, 0u, 0x202u) == SYLE_NESTED_CONTINUE);
        assert(svm_nested.gif());

        // VM_HSAVE_PA validation & persistence
        uint64_t hsave = 0x200000ULL;
        assert(vcpu.handle_virt_msr(0, SYLE_SVM_MSR_VM_HSAVE_PA, true, hsave) == SYLE_NESTED_CONTINUE);
        uint64_t hsave_read = 0;
        assert(vcpu.handle_virt_msr(0, SYLE_SVM_MSR_VM_HSAVE_PA, false, hsave_read) == SYLE_NESTED_CONTINUE);
        assert(hsave_read == 0x200000ULL);
        uint64_t bad_hsave = 0x123u;  // unaligned -> fault
        assert(vcpu.handle_virt_msr(0, SYLE_SVM_MSR_VM_HSAVE_PA, true, bad_hsave) == SYLE_NESTED_FAULT);
        assert(vcpu.release_nested() && !vcpu.nested_enabled());
    }

    void test_passthrough_and_hv_mmu() {
        syle::vmx::ept tables;
        syle::hv::mmu mmu = syle::make_ept_mmu(tables);
        assert(mmu.bound() && mmu.closed() && !mmu.ready() && mmu.root_pa() == 0);
        syle::hv root;
        syle::iommu_ops ops{};
        assert(!root.bind_iommu(&ops));
        ops.map_dma = [](void *, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept { return true; };
        ops.unmap_dma = [](void *, uint16_t, uint64_t, uint64_t) noexcept { return true; };
        ops.flush_iotlb = [](void *, uint16_t) noexcept { return true; };
        assert(root.bind_iommu(&ops) && root.iommu() == &ops);
    }

}  // namespace


    void test_cpp20_vmx_root_instruction_executor() {
        struct mock_vmx_host {
                uint64_t gpr[16]{};
                uint64_t last_rip{}, last_flags{}, last_field{}, ops{};
                uint64_t vmcs_info{}, pat{0x0007040600070406ULL};
                uint8_t ram[4096 * 4]{};
        } host{};

        nvmx vmcs{};
        vmcs.root = true;
        vmcs.active = true;
        vmcs.on_region = 0x1000u;
        vmcs.current = 0x2000u;
        vmcs.vmcs_region = 0x2000u;
        vmcs.physical_bits = 48u;
        nvmx parked[2]{};

        vmx_nested_insn_io io{};
        io.ctx = &host;
        io.vmcs = &vmcs;
        io.parked_vmcs = parked;
        io.parked_count = 2u;
        io.last_field = &host.last_field;
        io.vmx_ops_counter = &host.ops;
        io.caps.windows_profile = true;
        io.caps.pmu_available = true;
        io.l1_vmxe_active = true;
        io.l1_ia32e = true;
        io.l1_pic_active = true;
        io.vmcs_read = [](void *raw, uint32_t field, uint64_t *out) -> bool {
            const auto &h = *static_cast<const mock_vmx_host *>(raw);
            if (field == 0x440eu) { *out = h.vmcs_info; return true; }
            if (field == 0x0802u) { *out = 0x08u; return true; }
            if (field == 0x4816u) { *out = 0xa09bu; return true; }
            if (field == 0x6808u) { *out = 0u; return true; }
            if (field == 0x2802u) { *out = 0u; return true; }
            if (field == 0x2804u) { *out = h.pat; return true; }
            return false;
        };
        io.vmcs_write = [](void *raw, uint32_t field, uint64_t val) -> bool {
            auto &h = *static_cast<mock_vmx_host *>(raw);
            if (field == 0x681eu) { h.last_rip = val; return true; }
            if (field == 0x6820u) { h.last_flags = val; return true; }
            return false;
        };
        io.gpr_read = [](void *raw, unsigned r, uint64_t *out) -> bool {
            if (r >= 16u) return false;
            *out = static_cast<const mock_vmx_host *>(raw)->gpr[r];
            return true;
        };
        io.gpr_write = [](void *raw, unsigned r, uint64_t val) -> bool {
            if (r >= 16u) return false;
            static_cast<mock_vmx_host *>(raw)->gpr[r] = val;
            return true;
        };
        io.cs_identity = [](void *, uint64_t, uint64_t) -> bool { return true; };
        io.read_ram = [](void *raw, uint64_t gpa, void *out, size_t len) -> bool {
            auto &h = *static_cast<const mock_vmx_host *>(raw);
            if (gpa + len > sizeof(h.ram)) return false;
            std::memcpy(out, h.ram + gpa, len);
            return true;
        };
        io.write_ram = [](void *raw, uint64_t gpa, const void *src, size_t len) -> bool {
            auto &h = *static_cast<mock_vmx_host *>(raw);
            if (gpa + len > sizeof(h.ram)) return false;
            std::memcpy(h.ram + gpa, src, len);
            return true;
        };

        // Fast-path register VMWRITE (reason=25): regB=RAX(0) holds field 0x681e (GUEST_RIP), regA=RCX(1) holds value
        host.vmcs_info = (1u << 10) | (1u << 3) | (0u << 28);
        host.gpr[0] = 0x681eu;
        host.gpr[1] = 0xfeedfaceULL;
        assert(syle::vmx::execute_root_instruction(io, 25u, 0x4000u, 3u, 0u, 0x202u));
        assert(host.last_rip == 0x4003u && host.last_field == 0x681eu && host.ops == 1u);

        // Fast-path register VMREAD (reason=23): regB=RAX(0) holds field 0x681e, regA=RDX(2) receives value
        host.vmcs_info = (1u << 10) | (2u << 3) | (0u << 28);
        host.gpr[2] = 0u;
        assert(syle::vmx::execute_root_instruction(io, 23u, 0x4003u, 3u, 0u, 0x202u));
        assert(host.gpr[2] == 0xfeedfaceULL && host.last_rip == 0x4006u && host.ops == 2u);

        // Nested MSR reads via compiled C++20 read_nested_msr
        uint64_t msr_val = 0;
        assert(syle::vmx::read_nested_msr(io, 0x277u, msr_val) && msr_val == host.pat);
        assert(syle::vmx::read_nested_msr(io, 0x1d9u, msr_val) && msr_val == 0u);
        assert(syle::vmx::read_nested_msr(io, 0x480u, msr_val) && (msr_val & 0xffffffffULL) == NVMX_REVISION);

        // The owner must retire the CPU then EPT state before advancing RIP.
        unsigned steps = 0;
        mock_nested_execution exec{};
        exec.steps = &steps;
        exec.vmcs = &vmcs;
        exec.rip = &host.last_rip;
        io.execution = &exec;
        io.fetch_insn = [](void *, uint64_t, uint8_t out[15]) -> size_t {
            out[0] = 0x0f; out[1] = 0x01; out[2] = 0xc4;  // VMXOFF
            return 3;
        };
        assert(syle::vmx::execute_root_instruction(io, 26u, 0x4006u, 3u, 0u, 0x202u));
        assert(steps == 2u && !vmcs.root && host.last_rip == 0x4009u);
    }


    void test_cpp20_nested_vmcs_shadow_ept_and_parallel() {
        // 1. Pure VMX event validation
        assert(syle::vmx::event_valid(0u));
        assert(syle::vmx::event_valid(0x80000020u));          // external IRQ
        assert(syle::vmx::event_valid(0x80000202u));          // NMI
        assert(!syle::vmx::event_valid(0x80000203u));         // bad NMI vector
        assert(syle::vmx::event_valid(0x80000b0eu));          // #PF with error code
        assert(!syle::vmx::event_valid(0x8000030eu));         // #PF missing error code
        assert(syle::vmx::event_has_len(0x80000480u));        // soft int
        assert(!syle::vmx::event_has_len(0x80000020u));       // ext int has no len

        // 2. Shadow EPT init/reset/drop lifecycle
        struct ept_mock {
                uint64_t pages[4][512]{};
                unsigned alloc_count{}, release_count{}, flush_count{};
        } em{};
        vmx_nested_shadow_ept_io eio{};
        eio.ctx = &em;
        eio.alloc_page = [](void *raw) -> uint64_t {
            auto &m = *static_cast<ept_mock *>(raw);
            return (++m.alloc_count) * 4096ULL;
        };
        eio.map_page = [](void *raw, uint64_t hpa) -> uint64_t * {
            auto &m = *static_cast<ept_mock *>(raw);
            const unsigned idx = static_cast<unsigned>(hpa / 4096ULL);
            return (idx >= 1u && idx <= 4u) ? m.pages[idx - 1u] : nullptr;
        };
        eio.wb_page = [](void *, uint64_t) { return true; };
        eio.release_page = [](void *raw, uint64_t) {
            ++static_cast<ept_mock *>(raw)->release_count;
            return true;
        };
        eio.flush_ept = [](void *raw, uint64_t) {
            ++static_cast<ept_mock *>(raw)->flush_count;
            return true;
        };
        vmx_nested_win_ept_state wst{};
        assert(syle::vmx::win_ept_init(wst, eio));
        assert(wst.root_hpa == 4096ULL && wst.eptp == (4096ULL | 0x1eu) && wst.pages == 1u);
        assert(syle::vmx::win_ept_reset(wst, eio) && em.flush_count == 1u);
        syle::vmx::win_ept_drop(wst, eio);
        assert(wst.root_hpa == 0u && wst.pages == 0u && em.release_count == 1u && em.flush_count == 2u);

        // 3. Parallel L2 group coordination
        struct par_mock {
                unsigned submitted{}, bsp_runs{}, ap_waits{}, restored{}, pair_overlaps{}, all_overlaps{};
        } pm{};
        vmx_nested_parallel_io pio{};
        pio.ctx = &pm;
        pio.vcpu_count = 2u;
        pio.host_cpu_count = 2u;
        pio.local_vcpu_id = 0u;
        pio.pair = true;
        pio.peer_eligible = [](void *, unsigned) { return true; };
        pio.prepare_peer = [](void *, unsigned, unsigned, uint64_t *pp, unsigned *pr) {
            *pp = 0x10000ULL;
            *pr = 1u;
            return true;
        };
        const syle_hmp_group_ops group{
            .ctx = &pm,
            .submit = [](void *raw, unsigned owner, unsigned id, unsigned) {
                assert(owner == 1 && id == 1);
                ++static_cast<par_mock *>(raw)->submitted;
            },
            .local = [](void *raw, unsigned id, lvs_result *out, bool *valid) {
                assert(id == 0);
                ++static_cast<par_mock *>(raw)->bsp_runs;
                *out = LVS_EXIT; *valid = true;
                return true;
            },
            .join = [](void *raw, unsigned owner, lvs_result *out, bool *valid) {
                assert(owner == 1);
                ++static_cast<par_mock *>(raw)->ap_waits;
                *out = LVS_EXIT; *valid = true;
                return true;
            },
            .safe = nullptr,
        };
        pio.account_overlap = [](void *, unsigned, unsigned, bool, uint64_t *en, uint64_t *ex, uint64_t *sk) {
            *en = 1000u;
            *ex = 20000u;
            *sk = 100u;
        };
        pio.record_pair_overlap = [](void *raw, unsigned, unsigned, unsigned, unsigned, uint64_t) {
            ++static_cast<par_mock *>(raw)->pair_overlaps;
        };
        pio.record_all_overlap = [](void *raw) { ++static_cast<par_mock *>(raw)->all_overlaps; };
        pio.restore_peer = [](void *raw, unsigned, unsigned, uint64_t, unsigned, lvs_result) {
            ++static_cast<par_mock *>(raw)->restored;
        };
        assert(syle::vmx::run_parallel_l2_group(pio, group) == LVS_EXIT);
        assert(pm.submitted == 1u && pm.bsp_runs == 1u && pm.ap_waits == 1u && pm.restored == 1u);
        assert(pm.pair_overlaps == 1u && pm.all_overlaps == 1u);

        // 4. Preemption timer, debug CR0 exit, and cache intercept policy
        uint64_t ticks = 0;
        assert(syle::vmx::preempt_ticks(true, false, 0, 4u, nullptr, nullptr, ticks) && ticks == (UINT64_C(1) << 17));
        assert(syle::vmx::preempt_ticks(false, false, 0, 4u, nullptr, nullptr, ticks) && ticks == (UINT64_C(1) << 12));
        auto fake_tsc = [](void *, uint64_t *out) { *out = 5000u; return true; };
        assert(syle::vmx::preempt_ticks(false, true, 4000u, 4u, nullptr, fake_tsc, ticks) && ticks == 0u);
        assert(syle::vmx::preempt_ticks(false, true, 9000u, 4u, nullptr, fake_tsc, ticks) && ticks == (UINT64_C(1) << 15));
        assert(syle::vmx::debug_cr0_exit(0u, 0u, 0u));
        assert(syle::vmx::debug_cr0_exit(28u, 0u, 0u));
        assert(!syle::vmx::debug_cr0_exit(28u, 3u, 0u));
        assert(syle::vmx::debug_cr0_exit(31u, 0u, 0x486u));
        nvmx cvmcs{};
        assert(syle::vmx::cache_intercept_policy(cvmcs, 10u, 0u) == 0);
        assert(syle::vmx::cache_intercept_policy(cvmcs, 54u, 0u) == 0);
        assert(syle::vmx::cache_intercept_policy(cvmcs, 54u, UINT64_C(1) << 6) == 0);
    }


    void test_uefi_machine_c_bridge() {
        struct state {
            unsigned releases{};
            bool can_release{};
        } first{}, second{};
        const syle_uefi_machine_config cfg{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u, false, false, false, SYLE_STORAGE_LEGACY_VIRTIO};
        const auto release = [](void *raw) {
            auto &st = *static_cast<state *>(raw);
            ++st.releases;
            assert(!syle_uefi_machine_reap());  // Never reenter a release callback.
            return st.can_release;
        };

        assert(!syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted() && syle_uefi_machine_reap());
        assert(syle_uefi_machine_configure(&cfg, &first, nullptr, nullptr, release));
        assert(syle_uefi_machine_quiesce() && syle_uefi_machine_flush_storage());
        assert(!syle_uefi_machine_configure(&cfg, &second, nullptr, nullptr, release));
        assert(!first.releases && !second.releases);
        assert(!syle_uefi_machine_reap() && first.releases == 1u);
        assert(syle_uefi_machine_is_configured() && syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_configure(&cfg, &second, nullptr, nullptr, release));
        first.can_release = true;
        assert(syle_uefi_machine_reap() && first.releases == 2u);
        assert(!syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted());
        second.can_release = true;
        assert(syle_uefi_machine_configure(&cfg, &second, nullptr, nullptr, release));
        assert(syle_uefi_machine_reap() && second.releases == 1u);
        assert(syle_uefi_machine_reap() && second.releases == 1u);
    }

    void test_uefi_machine_config_and_flush() {
        struct state {
            unsigned flushes{}, quiesces{}, releases{};
            bool fail{};
        } probe{};
        const auto quiesce = [](void *raw) -> bool {
            ++static_cast<state *>(raw)->quiesces;
            return true;
        };
        const auto flush = [](void *raw) -> bool {
            auto &st = *static_cast<state *>(raw);
            ++st.flushes;
            assert(!syle_uefi_machine_flush_storage());  // No recursive backing call.
            return !st.fail;
        };
        const auto release = [](void *raw) -> bool {
            ++static_cast<state *>(raw)->releases;
            return true;
        };

        syle_uefi_machine_config out{};
        out.generation = 7u;
        assert(!syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_get_config(&out) && out.generation == 7u);
        assert(!syle_uefi_machine_flush_storage());
        assert(!syle_uefi_machine_configure(nullptr, &probe, quiesce, flush, release));
        syle_uefi_machine_config cfg{{SYLE_ACPI_PROFILE_FULL_PC}, 128u, 45u, true, true, true, SYLE_STORAGE_LEGACY_VIRTIO};
        cfg.profile.host_parallel = cfg.profile.runtime_smp = cfg.profile.native_irq_policy = true;
        cfg.profile.graphics = cfg.profile.disk_writable = cfg.profile.halt = true;
        assert(syle_uefi_machine_configure(&cfg, &probe, quiesce, flush, release));
        assert(syle_uefi_machine_get_config(&out) && out.profile.host_parallel && out.profile.runtime_smp &&
               out.profile.native_irq_policy && out.profile.graphics && out.profile.disk_writable &&
               out.profile.halt && out.profile.cpu_count == 128u && out.profile.nested);
        cfg.vcpu_count = 0u;
        assert(!syle_uefi_machine_configure(&cfg, &probe, quiesce, flush, release));
        cfg.vcpu_count = 129u;
        assert(!syle_uefi_machine_configure(&cfg, &probe, quiesce, flush, release));
        cfg.vcpu_count = 1u;
        using profile_value = std::underlying_type_t<syle_acpi_profile>;
        const profile_value invalid_profile = 99;
        std::memcpy(&cfg.profile.acpi_profile, &invalid_profile, sizeof invalid_profile);
        assert(!syle_uefi_machine_configure(&cfg, &probe, quiesce, flush, release));
        assert(probe.releases == 0u);
        assert(syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_get_config(nullptr));
        assert(syle_uefi_machine_get_config(&out) && out.generation == 45u && out.vcpu_count == 128u &&
               out.profile.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC && out.nested_enabled &&
               out.passthrough_enabled && out.allow_warm_reset);
        assert(syle_uefi_machine_flush_storage() && probe.flushes == 1u);
        assert(syle_uefi_machine_quiesce() && !syle_uefi_machine_is_faulted());
        probe.fail = true;
        assert(!syle_uefi_machine_flush_storage() && probe.flushes == 2u);
        assert(syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_quiesce() && !syle_uefi_machine_flush_storage());
        assert(probe.flushes == 2u && probe.quiesces == 1u);
        assert(syle_uefi_machine_get_config(&out) && out.generation == 45u);  // Evidence retained.
        assert(syle_uefi_machine_reap() && probe.releases == 1u);
        assert(!syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted() && !syle_uefi_machine_get_config(&out));

        probe.fail = false;
        const syle_uefi_machine_config fresh{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u, false, false, false, SYLE_STORAGE_LEGACY_VIRTIO};
        assert(syle_uefi_machine_configure(&fresh, &probe, quiesce, flush, release));
        assert(syle_uefi_machine_get_config(&out) && out.vcpu_count == 1u && out.generation == 0u &&
               out.profile.acpi_profile == SYLE_ACPI_PROFILE_MINIMAL && !out.nested_enabled &&
               !out.passthrough_enabled && !out.allow_warm_reset);
        assert(syle_uefi_machine_quiesce() && syle_uefi_machine_flush_storage());
        assert(probe.flushes == 3u && probe.quiesces == 2u);
        assert(syle_uefi_machine_reap() && probe.releases == 2u);
    }

    void test_uefi_machine_storage() {
        auto invalid = static_cast<syle_storage_backend>(0xffffffffu);
        auto cfg = syle_uefi_machine_config{{SYLE_ACPI_PROFILE_MINIMAL}, 1u, 0u,
                                            false, true, false, SYLE_STORAGE_LEGACY_VIRTIO};
        assert(syle_uefi_machine_storage_backend() == SYLE_STORAGE_LEGACY_VIRTIO);
        assert(!syle_uefi_machine_select_storage(SYLE_STORAGE_PASSTHROUGH_NVME));
        cfg.storage_backend = invalid;
        assert(!syle_uefi_machine_configure(&cfg, nullptr, nullptr, nullptr, nullptr));
        cfg.storage_backend = SYLE_STORAGE_LEGACY_VIRTIO;
        const auto fail_flush = [](void *) -> bool {
            assert(!syle_uefi_machine_select_storage(SYLE_STORAGE_LEGACY_VIRTIO));
            return false;
        };
        assert(syle_uefi_machine_configure(&cfg, nullptr, nullptr, fail_flush, nullptr));
        assert(!syle_uefi_machine_select_storage(invalid));
        assert(syle_uefi_machine_storage_backend() == SYLE_STORAGE_LEGACY_VIRTIO);
        assert(syle_uefi_machine_select_storage(SYLE_STORAGE_PASSTHROUGH_NVME));
        assert(syle_uefi_machine_get_config(&cfg) && cfg.storage_backend == SYLE_STORAGE_PASSTHROUGH_NVME);
        assert(!syle_uefi_machine_flush_storage() && syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_select_storage(SYLE_STORAGE_LEGACY_VIRTIO));
        assert(syle_uefi_machine_storage_backend() == SYLE_STORAGE_PASSTHROUGH_NVME);
        assert(syle_uefi_machine_reap());
        assert(syle_uefi_machine_storage_backend() == SYLE_STORAGE_LEGACY_VIRTIO);
    }

    void test_uefi_machine_platform_assembly() {
        constexpr uint64_t ram_size = 0x100000000u;
        ffc_state fwcfg{};
        const syle_uefi_machine_config cfg{{SYLE_ACPI_PROFILE_FULL_PC}, 6u, 103u, true, false, false, SYLE_STORAGE_LEGACY_VIRTIO};
        const auto init = [](ffc_state *fw, uint64_t ram, unsigned cpus, syle_acpi_profile profile) {
            assert(ram == ram_size && cpus == 6 && profile == SYLE_ACPI_PROFILE_FULL_PC);
            assert(!syle_uefi_machine_is_platform_assembled());
            assert(!syle_uefi_machine_flush_storage());  // The assembly owns the transaction.
            assert(!syle_uefi_machine_reap());
            ++fw->cursor;
            return !fw->ready;
        };
        const auto quiesce = [](void *) {
            assert(!syle_uefi_machine_flush_storage());  // Quiesce owns the transaction.
            return false;
        };
        assert(!syle_uefi_machine_is_platform_assembled());
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init) && fwcfg.cursor == 0u);
        assert(syle_uefi_machine_configure(&cfg, nullptr, quiesce, nullptr, nullptr));
        assert(!syle_uefi_machine_assemble_platform(nullptr, ram_size, init));
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, 0, init));
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, ram_size, nullptr));
        assert(syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted() && fwcfg.cursor == 0u);
        assert(syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init));
        assert(syle_uefi_machine_is_platform_assembled() && !syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init));
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init) && fwcfg.cursor == 1u);
        assert(!syle_uefi_machine_quiesce());
        assert(syle_uefi_machine_is_faulted() && !syle_uefi_machine_flush_storage());
        assert(syle_uefi_machine_reap() && !syle_uefi_machine_is_platform_assembled());

        assert(syle_uefi_machine_configure(&cfg, nullptr, nullptr, nullptr, nullptr));
        fwcfg.ready = true;
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init) && fwcfg.cursor == 2u);
        assert(!syle_uefi_machine_is_platform_assembled() && syle_uefi_machine_is_faulted());
        assert(!syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init) && fwcfg.cursor == 2u);
        assert(!syle_uefi_machine_quiesce() && !syle_uefi_machine_flush_storage());
        assert(syle_uefi_machine_reap() && !syle_uefi_machine_is_configured() && !syle_uefi_machine_is_faulted());

        fwcfg.ready = false;
        assert(syle_uefi_machine_configure(&cfg, nullptr, nullptr, nullptr, nullptr));
        assert(syle_uefi_machine_assemble_platform(&fwcfg, ram_size, init) && fwcfg.cursor == 3u);
        assert(syle_uefi_machine_reap() && !syle_uefi_machine_is_platform_assembled());
    }

    void test_three_phase_redesign() {
        // Phase 1: ABI & vendor-neutral page roles + quiet retire
        static_assert(SYLE_HV_EQUARANTINED == SYLE_GUEST_EQUARANTINED);
        static_assert(static_cast<int>(SG_MEMORY_EPT) == static_cast<int>(SYLE_PAGE_ROLE_STAGE2_TABLE));
        static_assert(static_cast<int>(SG_MEMORY_VMXON) == static_cast<int>(SYLE_PAGE_ROLE_HOST_VIRT_AREA));
        static_assert(static_cast<int>(SG_MEMORY_VMCS) == static_cast<int>(SYLE_PAGE_ROLE_VCPU_CONTROL_BLOCK));
        assert(vmx_quiet_retirement_valid(0x202u, 1u));
        assert(!vmx_quiet_retirement_valid(0x302u, 0u));

        // Platform chipset and router are VM components, no longer exposed by umach.
        bool reset_latched = false;
        syle::vm_devices::irq_sink sink{};
        sink.ctx = &reset_latched;
        sink.request_reset = [](void *ctx) noexcept { *static_cast<bool *>(ctx) = true; };
        syle::vm_devices::platform_chipset chipset;
        assert(chipset.bind(sink));
        syle::irq_router router;

        // Platform chipset PIO: CMOS, PCI host bridge, Port 0x92
        uint32_t v = 0;
        assert(chipset.handles_pio(0x70u) && chipset.handles_pio(0x92u));
        assert(chipset.pio_write(0, 0x70u, 1, 0x10u));
        assert(chipset.pio_write(0, 0x71u, 1, 0x5au));
        assert(chipset.pio_read(0, 0x71u, 1, v) && v == 0x5au);
        assert(chipset.pio_write(0, 0xcf8u, 4, 0x80000000u));
        assert(chipset.pio_read(0, 0xcfcu, 4, v) && v == 0x12378086u);

        // IRQ router: priority, TPR gating, NMI preemption, EOI
        assert(router.raise_vector(0, 0x30u));
        assert(router.raise_vector(0, 0x45u));
        assert(router.set_tpr(0, 0x40u));
        auto d0 = router.poll(0, true, false, false);
        assert(d0.kind == syle::irq_delivery_kind::none);  // 0x45 class == 4 <= TPR class 4
        assert(router.set_tpr(0, 0x30u));
        auto d1 = router.poll(0, false, false, false);
        assert(d1.kind == syle::irq_delivery_kind::need_window && d1.vector == 0x45u);
        auto d2 = router.poll(0, true, false, false);
        assert(d2.kind == syle::irq_delivery_kind::external_vector && d2.vector == 0x45u);
        assert(router.accept(0, d2));
        assert(router.raise_nmi(0));
        auto d3 = router.poll(0, false, true, false);
        assert(d3.kind == syle::irq_delivery_kind::nmi && d3.vector == 2u);
        assert(router.accept(0, d3));
        assert(router.eoi(0));

        assert(!reset_latched);
        assert(chipset.pio_write(0, 0x92u, 1, 0x03u));
        assert(reset_latched);
    }

    void test_cpp20_direct_acpi_tables() {
        uint8_t tables[SYLE_ACPI_WIN_TABLES_CAPACITY]{};
        uint8_t loader[SYLE_ACPI_WIN_LOADER_BYTES]{};
        uint8_t dir[SYLE_ACPI_WIN_DIRECTORY_BYTES]{};
        uint32_t tables_size = 0;

        assert(syle_acpi_build_windows_fwcfg(4u, tables, sizeof(tables), &tables_size, loader, sizeof(loader), dir,
                                             sizeof(dir)));
        assert(tables_size > 500u && tables_size < sizeof(tables));

        // Verify root pointer slots -> FACS, DSDT, HPET, FADT, MADT, SSDT
        auto rd32 = [&](uint32_t off) -> uint32_t {
            return static_cast<uint32_t>(tables[off]) | (static_cast<uint32_t>(tables[off + 1]) << 8) |
                   (static_cast<uint32_t>(tables[off + 2]) << 16) | (static_cast<uint32_t>(tables[off + 3]) << 24);
        };
        const uint32_t fadt_off = rd32(0u);
        const uint32_t madt_off = rd32(4u);
        const uint32_t hpet_off = rd32(8u);
        const uint32_t ssdt_off = rd32(12u);
        const uint32_t facs_off = rd32(fadt_off + 36u);
        const uint32_t dsdt_off = rd32(fadt_off + 40u);

        assert(facs_off == 64u && std::memcmp(tables + facs_off, "FACS", 4) == 0);
        assert(std::memcmp(tables + dsdt_off, "DSDT", 4) == 0);
        assert(std::memcmp(tables + hpet_off, "HPET", 4) == 0);
        assert(std::memcmp(tables + fadt_off, "FACP", 4) == 0);
        assert(std::memcmp(tables + madt_off, "APIC", 4) == 0);
        assert(std::memcmp(tables + ssdt_off, "SSDT", 4) == 0);

        // Verify valid zero ACPI checksums on static SDTs; FADT checksum byte must start at 0
        // because OVMF etc/table-loader runs ADD_POINTER (FACS/DSDT) then ADD_CHECKSUM (CalculateCheckSum8).
        assert(syle::vm_devices::acpi_builder::checksum(tables + dsdt_off, rd32(dsdt_off + 4u)) == 0u);
        assert(syle::vm_devices::acpi_builder::checksum(tables + hpet_off, 56u) == 0u);
        assert(tables[fadt_off + 9u] == 0u);
        assert(syle::vm_devices::acpi_builder::checksum(tables + madt_off, rd32(madt_off + 4u)) == 0u);
        assert(syle::vm_devices::acpi_builder::checksum(tables + ssdt_off, rd32(ssdt_off + 4u)) == 0u);
        assert(tables[madt_off + 46u] == 4u);  // IOAPIC ID == cpu_count
        assert(ssdt_off + rd32(ssdt_off + 4u) == tables_size);

        // Simulate OVMF etc/table-loader ADD_POINTER + ADD_CHECKSUM on a copy of tables
        uint8_t sim[SYLE_ACPI_WIN_TABLES_CAPACITY]{};
        std::memcpy(sim, tables, tables_size);
        constexpr uint32_t kSimBase = 0x7fe00000u;
        auto sim_rd32 = [&](uint32_t off) -> uint32_t {
            return static_cast<uint32_t>(sim[off]) | (static_cast<uint32_t>(sim[off + 1]) << 8) |
                   (static_cast<uint32_t>(sim[off + 2]) << 16) | (static_cast<uint32_t>(sim[off + 3]) << 24);
        };
        auto sim_wr32 = [&](uint32_t off, uint32_t v) {
            sim[off + 0] = static_cast<uint8_t>(v & 0xffu);
            sim[off + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
            sim[off + 2] = static_cast<uint8_t>((v >> 16) & 0xffu);
            sim[off + 3] = static_cast<uint8_t>((v >> 24) & 0xffu);
        };
        auto ldr_rd32 = [&](size_t off) -> uint32_t {
            return static_cast<uint32_t>(loader[off]) | (static_cast<uint32_t>(loader[off + 1]) << 8) |
                   (static_cast<uint32_t>(loader[off + 2]) << 16) | (static_cast<uint32_t>(loader[off + 3]) << 24);
        };
        for (size_t cmd = 0; cmd < SYLE_ACPI_WIN_LOADER_BYTES; cmd += 128u) {
            const uint32_t kind = ldr_rd32(cmd);
            if (kind == 2u) {  // ADD_POINTER
                const uint32_t ptr_off = ldr_rd32(cmd + 4u + 112u);
                assert(loader[cmd + 4u + 116u] == 4u);
                sim_wr32(ptr_off, sim_rd32(ptr_off) + kSimBase);
            } else if (kind == 3u) {  // ADD_CHECKSUM (EDK2 CalculateCheckSum8)
                const uint32_t res_off = ldr_rd32(cmd + 4u + 56u);
                const uint32_t start = ldr_rd32(cmd + 4u + 60u);
                const uint32_t len = ldr_rd32(cmd + 4u + 64u);
                sim[res_off] = static_cast<uint8_t>(0u - syle::vm_devices::acpi_builder::checksum(sim + start, len));
            }
        }
        assert(sim_rd32(fadt_off + 36u) == kSimBase + facs_off);
        assert(sim_rd32(fadt_off + 40u) == kSimBase + dsdt_off);
        assert(syle::vm_devices::acpi_builder::checksum(sim + fadt_off, 244u) == 0u);

        // Verify 128-CPU SSDT fits cleanly within static buffer capacity
        uint32_t max_size = 0;
        assert(syle_acpi_build_windows_fwcfg(128u, tables, sizeof(tables), &max_size, loader, sizeof(loader), dir,
                                             sizeof(dir)));
        assert(max_size <= sizeof(tables));

        // Verify explicit vm_profile presets, from_mach conversion, and C ABI round-trip
        constexpr auto min_p = syle::vm_profile::minimal();
        constexpr auto pc_p = syle::vm_profile::full_pc();
        assert(min_p.acpi_profile == SYLE_ACPI_PROFILE_MINIMAL && !min_p.native_irq_policy);
        assert(pc_p.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC && pc_p.native_irq_policy && pc_p.tsc_sync);
        constexpr auto pc_c = pc_p.to_c();
        constexpr auto pc_rt = syle::vm_profile::from_c(pc_c);
        assert(pc_rt.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC && pc_rt.native_irq_policy && pc_rt.tsc_sync);
        struct mock_mach {
            bool host_parallel, runtime_smp, guest_smp, nested_vmx;
            bool pci_passthrough, passthrough_default, graphics, persistent, full_pc_acpi;
            bool warm_restart, win_guest_policy, msr_bmp, high_ram, tsc_sync, s5_menu;
        };
        constexpr mock_mach mm{true, true, true, true, true, false, true, true, true, true, true, true, true, true, true};
        constexpr auto mp = syle::vm_profile::from_mach(mm);
        assert(mp.acpi_profile == SYLE_ACPI_PROFILE_FULL_PC && mp.host_parallel && mp.runtime_smp &&
               mp.smp && mp.nested && mp.pci_passthrough && mp.graphics && mp.disk_writable &&
               mp.warm_restart && mp.native_irq_policy && mp.msr_bitmap && mp.high_ram &&
               mp.tsc_sync && mp.s5_menu);

        // Verify C++20 l1_latency_monitor (retired from hv/firmware_l1_latency.inc)
        l1_latency lat{};
        syle_l1_latency_cpuid_regs regs{};
        assert(!syle_l1_latency_cpuid(&lat, 1u, SYLE_L1_LATENCY_CPUID, 1u, false, 1000u, &regs));
        assert(syle_l1_latency_cpuid(&lat, 1u, SYLE_L1_LATENCY_CPUID, 1u, true, 1000u, &regs));
        assert(lat.active && lat.begin == 1000u && regs.a == SYLE_L1_LATENCY_CPUID && regs.d == 1u);
        syle_l1_latency_slot(&lat, false, true, 1200u);
        syle_l1_latency_slot(&lat, true, false, 1550u);
        assert(lat.slots == 1u && lat.wait == 350u && lat.wait_max == 350u);
        assert(syle_l1_latency_cpuid(&lat, 1u, SYLE_L1_LATENCY_CPUID, 2u, true, 2000u, &regs));
        assert(!lat.active && lat.end == 2000u);

        // Verify C++20 lapic_register_mmio (retired from hv/firmware_lapic_register.inc)
        guest_apic apic{};
        guest_apic_effect eff{};
        uint32_t svr = 0x1ffu;
        assert(syle_lapic_register_mmio(&apic, 0xf0u, true, &svr, 100u, &eff));
        assert(apic.irq.svr == 0x1ffu);
        uint32_t bad_svr = 0x400u;
        assert(!syle_lapic_register_mmio(&apic, 0xf0u, true, &bad_svr, 100u, &eff));
    }

static void test_nested_tsc_fallback_staging() {
    uint32_t sequence = 7;
    const uint32_t fields[] = {0x4002u, 0x401eu, 0x681eu};
    constexpr uint64_t offset = 1u << 3, scaling = 1u << 25, trap = 1u << 12;
    uint64_t values[] = {offset, scaling, 0x1000};
    struct stage {
        unsigned calls;
        bool reject_secondary;
    } st{0, true};
    const auto write = [](void *ctx, uint32_t field, uint64_t value) {
        auto &s = *static_cast<stage *>(ctx);
        ++s.calls;
        assert((field == 0x4002u && value == trap) || (field == 0x401eu && value == 0));
        return !(s.reject_secondary && field == 0x401eu);
    };
    assert(vmx_nested_revalidate_tsc_scaling(&sequence, true, fields, 3, values, &st, write) && st.calls == 0);
    assert(!vmx_nested_revalidate_tsc_scaling(&sequence, false, fields, 3, values, &st, write));
    assert(st.calls == 2 && sequence == 7 && values[0] == offset && values[1] == scaling && values[2] == 0x1000);
    st.reject_secondary = false;
    assert(vmx_nested_revalidate_tsc_scaling(&sequence, false, fields, 3, values, &st, write));
    assert(st.calls == 4 && sequence == 0 && values[0] == trap && values[1] == 0 && values[2] == 0x1000);
}

int main() {
    test_nested_tsc_fallback_staging();
    test_backend_field_exit_and_smp_lanes();
    test_vendor_neutral_exit_dispatcher_for_vmx_and_svm();
    test_hvcpu_opaque_vmx_and_svm_nested_engines();
    test_passthrough_and_hv_mmu();
    test_cpp20_vmx_root_instruction_executor();
    test_cpp20_nested_vmcs_shadow_ept_and_parallel();
    test_three_phase_redesign();
    test_umach_api();
    test_uefi_machine_c_bridge();
    test_uefi_machine_config_and_flush();
    test_uefi_machine_storage();
    test_uefi_machine_platform_assembly();
    test_cpp20_direct_acpi_tables();
    {
        struct fg_mock {
            unsigned solos = 0, preps = 0, restores = 0;
            uint64_t overlap = 0;
        } fm{};
        vmx_nested_fixed_group_io fio{
            &fm, 0u, 3u, 3u, false,
            [](void *c, unsigned) -> lvs_result { ++static_cast<fg_mock *>(c)->solos; return LVS_EXIT; },
            [](void *, unsigned id) -> bool { return id == 1u; },
            [](void *c, unsigned, uint32_t *sr) -> bool { ++static_cast<fg_mock *>(c)->preps; *sr = 7u; return true; },
            [](void *, const bool *run, unsigned n, lvs_result *out, bool *ve) -> bool {
                assert(n == 3u && run[0] && run[1] && !run[2]);
                out[0] = LVS_EXIT; ve[0] = true;
                out[1] = LVS_EXIT; ve[1] = true;
                return true;
            },
            [](void *c, uint64_t mask) { static_cast<fg_mock *>(c)->overlap = mask; },
            [](void *c, unsigned id, uint32_t sr, lvs_result o) -> bool {
                assert(id == 1u && sr == 7u && o == LVS_EXIT);
                ++static_cast<fg_mock *>(c)->restores; return true;
            },
            []() { assert(false); },
        };
        assert(vmx_nested_run_fixed_group(&fio) == LVS_EXIT && fm.solos == 1u);
        fio.pair = true;
        assert(vmx_nested_run_fixed_group(&fio) == LVS_EXIT && fm.preps == 1u && fm.restores == 1u && fm.overlap == 3u);
    }
    std::puts("Unified VMX/SVM backend, nested-opaque hvcpu, C++20 VMX/SVM nested engines, and exit_dispatcher PASS");
    return 0;
}
