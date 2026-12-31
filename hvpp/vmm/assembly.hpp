#ifndef SYLE_VMM_ASSEMBLY_HPP
#define SYLE_VMM_ASSEMBLY_HPP

#include <stddef.h>
#include <stdint.h>

#include "../vm/pc_board.hpp"
#include "../vm/vm.hpp"
#include "admit.hpp"
#include "quota.hpp"

namespace vmm {

    struct assembly_cfg {
        uint64_t ram_sz{};
        uint64_t mmio_base{};
        uint64_t mmio_sz{};
        const void *fw_img{};
        size_t fw_sz{};
        const void *vars_img{};
        size_t vars_sz{};
        syle::host_phys_write_fn phys_write{};
        void *phys_write_ctx{};
        bool pci_pt{};
        const uint16_t *pt_bdfs{};
        unsigned pt_count{};
    };

    // 无独立生命周期状态机的纯资源回执：仅记录本轮装配已分配/授权/映射/授予的物理资源，
    // 供 VMM 控制面按设备与 DMA-before-release 顺序回滚与拆卸；支持 constinit 零初始化。
    struct assembly_receipt {
        static constexpr size_t kMaxPtGrants = admit::kMaxGuestSlots;

        constexpr assembly_receipt() noexcept = default;
        constexpr ~assembly_receipt() noexcept {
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
        uint64_t fw_sz{};
        uint64_t vars_gpa{};
        uint64_t vars_sz{};
        mem_grant low_grant{};
        mem_grant high_grant{};
        mem_grant fw_grant{};
        mem_grant vars_grant{};
        pt_grant pt_grants[kMaxPtGrants]{};
        bool pt_active[kMaxPtGrants]{};
        unsigned pt_count{};
        bool low_authorized{};
        bool high_authorized{};
        bool fw_authorized{};
        bool vars_authorized{};
        bool low_mapped{};
        bool high_mapped{};
        bool fw_mapped{};
        bool vars_mapped{};
        syle::pc_firmware_state firmware{};
        bool close_devs_on_teardown{};

        [[nodiscard]] constexpr unsigned pt_assigned_count() const noexcept {
            unsigned n = 0;
            for (unsigned i = 0; i < pt_count; ++i) {
                if (pt_active[i])
                    ++n;
            }
            return n;
        }

        [[nodiscard]] constexpr bool mem_unmapped() const noexcept {
            return !low_mapped && !high_mapped && !fw_mapped && !vars_mapped;
        }

        [[nodiscard]] constexpr bool devs_closed() const noexcept {
            return !firmware.active() && !close_devs_on_teardown;
        }

        [[nodiscard]] constexpr bool dma_cleared() const noexcept {
            return pt_count == 0;
        }

        [[nodiscard]] constexpr bool empty() const noexcept {
            return !vm_id && !low_authorized && !high_authorized && !fw_authorized && !vars_authorized &&
                   mem_unmapped() && devs_closed() && dma_cleared() &&
                   low_grant.id == 0 && high_grant.id == 0 && fw_grant.id == 0 && vars_grant.id == 0;
        }
    };

    // VMM 内部无状态机 VM 装配与逆序拆卸机制，仅通过 syle::vm 与 syle::pc_board 公共接口运作。
    struct vm_assembly final {
        static constexpr uint64_t kPageSize = syle::pc_board::kPageSize;
        static constexpr size_t kMaxPtGrants = admit::kMaxGuestSlots;
        static constexpr uint8_t kPermRwx = 7u;
        static constexpr uint8_t kPermRx = 5u;
        static constexpr uint8_t kMemTypeWb = 6u;

        // 要求 vm_id 在 mm 与 dm 中无任何活跃或滞留授权，且 receipt 为空。
        // 若装配中途失败，立即按 unmap -> revoke_window -> try_free 逆序回滚；
        // 无法即时释放的资源保留在 receipt 中供 try_teardown 重试。
        [[nodiscard]] static bool assemble(const assembly_cfg &cfg, quota &mm, admit &dm, syle::vm &dst,
                                           uint64_t vm_id, assembly_receipt &receipt) noexcept;

        // 仅同步 Stage-2 MMU 状态，不维护额外电源或生命周期状态机。
        [[nodiscard]] static bool reset(syle::vm &dst) noexcept;

        // 阶段 1：执行 VM 侧独立设备清理（板级固件注销、非持有虚拟总线关闭）与 DMA-before-memory 门控下的
        // Stage-2 vmem 解映射与关闭。与 AGENTS.md 第 3 节一致：非持有虚拟总线/固件失败仅标记失败并保留重试状态，
        // 不阻断独立 Guest RAM vmem 解映射与关闭；仅直通 DMA 未完全回收时阻断 Stage-2 关闭。
        // 不释放物理内存配额，供宿主协调层先终止宿主 Stage-2 域再执行配额返还。
        [[nodiscard]] static bool try_close_vm(admit &dm, syle::vm &dst,
                                               assembly_receipt &receipt) noexcept;

        // 阶段 2：仅在直通 DMA 清零、Stage-2 vmem 解映射/关闭且宿主 Stage-2 域终止后执行配额窗口撤销、
        // 物理内存释放与隔离回收（非持有虚拟总线/固件失败不阻断独立配额返还）。
        // 仅当全部配额归还且 devs_closed() 均完成时才重置 receipt；若仍有残留 DMA/映射标记则 fail-closed 返回 false。
        [[nodiscard]] static bool try_release_quota(quota &mm, assembly_receipt &receipt) noexcept;

        // 便捷组合接口（无外部宿主域终止步骤时使用）：依次执行 try_close_vm 与（满足 DMA/vmem 条件时的）try_release_quota。
        [[nodiscard]] static bool try_teardown(quota &mm, admit &dm, syle::vm &dst,
                                               assembly_receipt &receipt) noexcept;
    };

}  // namespace vmm

#endif /* SYLE_VMM_ASSEMBLY_HPP */
