#ifndef SYLE_VMM_ASSEMBLY_HPP
#define SYLE_VMM_ASSEMBLY_HPP

#include <stddef.h>
#include <stdint.h>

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

    // 无独立生命周期状态机的纯资源回执：仅记录本轮装配已分配/映射/授予的物理资源，
    // 供 VMM 控制面按 DMA-before-release 顺序回滚与拆卸；支持 constinit 零初始化。
    struct assembly_receipt {
        static constexpr size_t kMaxPtGrants = admit::kMaxGuestSlots;

        constexpr assembly_receipt() noexcept = default;
        ~assembly_receipt() noexcept {
            if (!empty())
                __builtin_trap();
        }
        assembly_receipt(const assembly_receipt &) = delete;
        assembly_receipt &operator=(const assembly_receipt &) = delete;
        assembly_receipt(assembly_receipt &&) = delete;
        assembly_receipt &operator=(assembly_receipt &&) = delete;

        uint64_t vm_id{};
        uint64_t low_ram_sz{};
        uint64_t high_ram_base{};
        uint64_t high_ram_sz{};
        uint64_t fw_gpa{};
        mem_grant low_grant{};
        mem_grant high_grant{};
        mem_grant fw_grant{};
        pt_grant pt_grants[kMaxPtGrants]{};
        bool pt_active[kMaxPtGrants]{};
        unsigned pt_count{};
        bool low_mapped{};
        bool high_mapped{};
        bool fw_mapped{};
        bool stubs_registered{};
        bool close_devs_on_teardown{};

        [[nodiscard]] constexpr unsigned pt_assigned_count() const noexcept {
            unsigned n = 0;
            for (unsigned i = 0; i < pt_count; ++i) {
                if (pt_active[i])
                    ++n;
            }
            return n;
        }

        [[nodiscard]] constexpr bool empty() const noexcept {
            return !vm_id && !low_mapped && !high_mapped && !fw_mapped && !stubs_registered &&
                   low_grant.id == 0 && high_grant.id == 0 && fw_grant.id == 0 && pt_count == 0;
        }
    };

    // VMM 内部无状态机 VM 装配与逆序拆卸机制，仅通过 syle::vm 公共机制接口运作。
    struct vm_assembly final {
        static constexpr uint64_t kPageSize = 4096u;
        static constexpr size_t kMaxPtGrants = admit::kMaxGuestSlots;
        static constexpr uint8_t kPermRwx = 7u;
        static constexpr uint8_t kPermRx = 5u;
        static constexpr uint8_t kMemTypeWb = 6u;

        // 要求 vm_id 在 mm 与 dm 中无任何活跃或滞留授权，且 receipt 为空。
        // 若装配中途失败，立即逆序回滚；无法即时释放的资源保留在 receipt 中供 try_teardown 重试。
        [[nodiscard]] static bool assemble(const assembly_cfg &cfg, quota &mm, admit &dm, syle::vm &dst,
                                           uint64_t vm_id, assembly_receipt &receipt) noexcept;

        // 仅同步 Stage-2 MMU 状态，不维护额外电源或生命周期状态机。
        [[nodiscard]] static bool reset(syle::vm &dst) noexcept;

        // 严格按 DMA-before-release 逆序拆卸：先卸载固件桩与设备、吊销全部直通 DMA 设备，
        // 仅在 DMA 清零后关闭 Stage-2，再释放物理内存授权。全部清空时重置 receipt 并返回 true。
        [[nodiscard]] static bool try_teardown(quota &mm, admit &dm, syle::vm &dst,
                                               assembly_receipt &receipt) noexcept;
    };

}  // namespace vmm

#endif /* SYLE_VMM_ASSEMBLY_HPP */
