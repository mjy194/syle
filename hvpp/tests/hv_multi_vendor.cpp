#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/hv.hpp"
#include "../hv/hvcpu.hpp"
#include "../hv/native/cache_ops.hpp"
#include "../hv/passthrough.hpp"
#include "../hv/svm/svm_backend.hpp"
#include "../hv/svm/svm_nested_engine.hpp"
#include "../hv/vmx/nested/vmx_nested_engine.hpp"
#include "../hv/vmx/nested/vmx_nested_insn.hpp"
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

    void test_passthrough_and_stage2_mmu() {
        syle::ept tables;
        syle::stage2_mmu mmu = syle::make_ept_stage2_mmu(tables);
        assert(mmu.bound() && mmu.closed() && !mmu.ready() && mmu.root_pointer() == 0);
    }

}  // namespace


    void test_cpp20_vmx_root_instruction_executor() {
        struct mock_vmx_host {
                uint64_t gpr[16]{};
                uint64_t last_rip{}, last_flags{}, last_field{}, ops{};
                uint64_t vmcs_info{}, pat{0x0007040600070406ULL};
                unsigned drops_cpu{}, drops_ept{};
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
        io.drop_cpu = [](void *raw) { ++static_cast<mock_vmx_host *>(raw)->drops_cpu; };
        io.drop_ept = [](void *raw) { ++static_cast<mock_vmx_host *>(raw)->drops_ept; };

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
    }

int main() {
    test_backend_field_exit_and_smp_lanes();
    test_vendor_neutral_exit_dispatcher_for_vmx_and_svm();
    test_hvcpu_opaque_vmx_and_svm_nested_engines();
    test_passthrough_and_stage2_mmu();
    test_cpp20_vmx_root_instruction_executor();
    std::puts("Unified VMX/SVM backend, nested-opaque hvcpu, C++20 VMX/SVM nested engines, and exit_dispatcher PASS");
    return 0;
}
