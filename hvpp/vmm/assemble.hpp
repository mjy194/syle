#ifndef SYLE_VMM_ASSEMBLE_HPP
#define SYLE_VMM_ASSEMBLE_HPP

#include <stddef.h>
#include <stdint.h>

#include <hv/hv.hpp>
#include "../vm/vm.hpp"
#include "admit.hpp"
#include "quota.hpp"

namespace vmm {

    struct assembly_cfg {
        uint32_t vcpus{};
        uint64_t ram_sz{};
        uint64_t mmio_base{};
        uint64_t mmio_sz{};
        const void *fw_img{};
        size_t fw_sz{};
        bool nested{};
        bool pci_pt{};
        const uint16_t *pt_bdfs{};
        unsigned pt_count{};
    };

    // VMM 内部无独立状态机的 VM 装配与逆序拆卸机制：
    // 仅持有已分配资源回执（物理内存授予、Stage-2 映射标记、直通设备授予与固件桩标记），
    // 不维护独立电源或生命周期状态机；全部 VM 操作经由 syle::vm 公共机制接口完成。
    class vm_assembly final {
        public:
            static constexpr uint64_t kPageSize = 4096u;
            static constexpr size_t kMaxPtGrants = admit::kMaxGuestSlots;
            static constexpr uint8_t kPermRwx = 7u;
            static constexpr uint8_t kPermRx = 5u;
            static constexpr uint8_t kMemTypeWb = 6u;

            constexpr vm_assembly() noexcept = default;
            vm_assembly(const vm_assembly &) = delete;
            vm_assembly &operator=(const vm_assembly &) = delete;
            vm_assembly(vm_assembly &&) = delete;
            vm_assembly &operator=(vm_assembly &&) = delete;

            // 要求 vm_id 在 quota 与 admit 中拥有独占、干净的资源池（无在用或保留授予）；
            // 若校验失败则在产生任何副作用前直接拒绝。
            [[nodiscard]] bool assemble(const assembly_cfg &cfg, quota &mm, admit &dm, syle::hv &arch, syle::vm &dst,
                                        uint64_t vm_id = 1) noexcept;
            [[nodiscard]] bool sync_reset(syle::vm &dst) noexcept;
            [[nodiscard]] bool try_teardown(quota &mm, admit &dm, syle::vm &dst) noexcept;

            [[nodiscard]] bool assembled() const noexcept { return _vm_id != 0 && !has_pending_partial(); }
            [[nodiscard]] bool has_resources() const noexcept;
            [[nodiscard]] uint64_t vm_id() const noexcept { return _vm_id; }
            [[nodiscard]] uint64_t low_ram_size() const noexcept { return _low_ram_sz; }
            [[nodiscard]] uint64_t high_ram_base() const noexcept { return _high_ram_base; }
            [[nodiscard]] uint64_t high_ram_size() const noexcept { return _high_ram_sz; }
            [[nodiscard]] uint64_t fw_gpa() const noexcept { return _fw_gpa; }
            [[nodiscard]] unsigned pt_assigned_count() const noexcept {
                unsigned n = 0;
                for (unsigned i = 0; i < _pt_count; ++i) {
                    if (_pt_active[i])
                        ++n;
                }
                return n;
            }

        private:
            [[nodiscard]] bool has_pending_partial() const noexcept;
            bool rollback_partial(quota &mm, admit &dm, syle::vm &dst) noexcept;
            void clear_receipt() noexcept;

            uint64_t _vm_id{};
            uint64_t _low_ram_sz{};
            uint64_t _high_ram_base{};
            uint64_t _high_ram_sz{};
            uint64_t _fw_gpa{};
            mem_grant _low_grant{};
            mem_grant _high_grant{};
            mem_grant _fw_grant{};
            pt_grant _pt_grants[kMaxPtGrants]{};
            bool _pt_active[kMaxPtGrants]{};
            unsigned _pt_count{};
            bool _low_mapped{};
            bool _high_mapped{};
            bool _fw_mapped{};
            bool _stubs_registered{};
    };

}  // namespace vmm

#endif /* SYLE_VMM_ASSEMBLE_HPP */
