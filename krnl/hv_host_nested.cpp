#include "hv_host_runtime.hpp"

#if defined(SYLE_KERNEL) && defined(SYLE_NESTED_VMX)
#include "../hvpp/hv/vmx/vmx_backend.hpp"

namespace syle::mach::detail_rt {

    namespace {
#ifdef SYLE_NESTED_EXTENDED_PROFILE
        constexpr bool kExtended = true;
#else
        constexpr bool kExtended = false;
#endif
#ifdef SYLE_NESTED_VMX_TIMER
        constexpr bool kTimer = true;
#else
        constexpr bool kTimer = false;
#endif

        // A platform grant, not an execution owner: the VMX vCPU borrows
        // VMCS02 until its prior bound-core clear/VMCS teardown. The physical
        // page is released only in the existing final machine phase.
        struct nested_grant {
                vmx::backend::nested_handle arch{};
                vp *borrower{};
                uint64_t pa{};
                void *va{};
        };
        constinit nested_grant grants[kMachineCount][kMaxRuntimeVcpus]{};

        bool acquire_vmcs02(void *ctx, uint64_t &pa, void *&va) noexcept {
            auto &grant = *static_cast<nested_grant *>(ctx);
            if (!grant.borrower || !grant.arch || grant.pa != 0u || !krnl_host_alloc_page(nullptr, pa, va))
                return false;
            grant.pa = pa;
            grant.va = va;
            return true;
        }
    }  // namespace

    bool krnl_nested_bind_vcpu(uint32_t vcpu_id, vcpu &vc) noexcept {
        if (vcpu_id >= kMaxRuntimeVcpus || !vc.hw() || vc.hw()->vcpu_id() != vcpu_id)
            return false;
        auto &grant = grants[runtime().index][vcpu_id];
        if (grant.arch || grant.borrower || grant.pa)
            return false;
        const vmx::backend::nested_plat services{
            &grant, acquire_vmcs02, read_tsc, detect_phys_addr_bits,
            krnl_guest_gpa_rw, krnl_gva_to_gpa, kExtended && runtime().index == 0, kTimer};
        grant.arch = vmx::backend::attach_nested(*vc.hw(), &services);
        if (!grant.arch)
            return false;
        grant.borrower = vc.hw();
        vc.bind_nested_sink({grant.arch.sink_context(), nullptr, vmx::backend::read_nested_msr});
        return true;
    }

    void krnl_nested_recover_entry_fault(uint32_t vcpu_id, const hv_exit &exit, exit_act &act) noexcept {
        auto *g_vmm = runtime().manager;
        if (!g_vmm || act != exit_act::fault || vcpu_id >= kMaxRuntimeVcpus)
            return;
        auto *vc = g_vmm->cpu(vcpu_id);
        if (vmx::backend::recover_nested_entry(grants[runtime().index][vcpu_id].arch, vc ? vc->hw() : nullptr, exit))
            act = exit_act::cont;
    }

    bool krnl_nested_clear_vcpu_l2_vmcs(uint32_t vcpu_id, vp &hw) noexcept {
        if (vcpu_id >= kMaxRuntimeVcpus)
            return false;
        auto &grant = grants[runtime().index][vcpu_id];
        // The domain may retry teardown after a later VP release failure.
        // An already returned borrow has no second VMCLEAR obligation.
        if (!grant.arch)
            return !grant.borrower;
        if (grant.borrower != &hw || hw.vcpu_id() != vcpu_id || hw.nested_l2_active())
            return false;
        if (grant.pa && hw.clear_nested_l2_vmcs(grant.pa) != hv_status::ok)
            return false;
        grant.arch = {};
        grant.borrower = nullptr;
        return true;
    }

    bool krnl_nested_release_all_l2_vmcs() noexcept {
        bool ok = true;
        for (auto &grant : grants[runtime().index]) {
            if (grant.arch || grant.borrower || (grant.pa && !krnl_host_try_free_page(nullptr, grant.pa, grant.va))) {
                ok = false;
                continue;
            }
            grant = {};
        }
        return ok;
    }

    void krnl_nested_on_quiesce_vcpu(uint32_t vcpu_id, bool drained_l2) noexcept {
        if (vcpu_id < kMaxRuntimeVcpus)
            vmx::backend::quiesce_nested(grants[runtime().index][vcpu_id].arch, drained_l2);
    }

}  // namespace syle::mach::detail_rt
#endif
