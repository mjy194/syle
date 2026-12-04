#include <cassert>
#include <cstdio>

#include "../hv/hv.hpp"
#include "../hv/native/cache_ops.hpp"
#include "../hv/nested_ops.h"
#include "../hv/passthrough.hpp"
#include "../hv/svm/svm_backend.hpp"
#include "../hv/vmx/vmx_backend.hpp"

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

int main() {
    test_backend_field_translation_and_smp_lanes();
    test_passthrough_and_iommu_fail_closed();
    test_stage2_mmu_ept_wrapper();
    std::puts("HV multi-vendor (Intel VMX / AMD SVM), SMP lanes, stage2_mmu, and passthrough/IOMMU PASS");
    return 0;
}
