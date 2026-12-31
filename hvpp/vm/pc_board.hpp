#ifndef SYLE_VM_PC_BOARD_HPP
#define SYLE_VM_PC_BOARD_HPP

#include <stddef.h>
#include <stdint.h>

#include <hv/hv_types.hpp>

namespace syle {

    class bus;

    // 宿主物理页写入回调：向物理地址 hpa 写入 [src, src + len) 字节。
    // 由宿主层注入，vm 层不直接映射或解引用宿主物理内存。
    using host_phys_write_fn = bool (*)(void *ctx, uint64_t hpa, const void *src, size_t len) noexcept;

    struct pc_board_spec {
        uint64_t ram_sz{};
        uint64_t mmio_base{};
        uint64_t mmio_sz{};
        size_t fw_sz{};
        size_t vars_sz{};
    };

    struct pc_mem_layout {
        uint64_t low_ram_base{};
        uint64_t low_ram_sz{};
        uint64_t high_ram_base{};
        uint64_t high_ram_sz{};
        uint64_t fw_gpa{};
        uint64_t fw_sz{};
        uint64_t vars_gpa{};
        uint64_t vars_sz{};
    };

    // 记录本次板级装配注册的固件桩与只读 ROM 写忽略区间；支持 constinit 零初始化。
    struct pc_firmware_state {
        bool port92_registered{};
        bool cpuhp_registered{};
        bool tpm_registered{};
        bool rom_write_ignore_registered{};
        uint64_t rom_base{};
        uint64_t rom_size{};

        [[nodiscard]] constexpr bool stubs_registered() const noexcept {
            return port92_registered && cpuhp_registered && tpm_registered;
        }

        [[nodiscard]] constexpr bool active() const noexcept {
            return port92_registered || cpuhp_registered || tpm_registered || rom_write_ignore_registered;
        }
    };

    // x86 PC 板级内存布局计算、固件/NVRAM 镜像装载与固件桩原子注册组件（纯 vm 层机制）。
    struct pc_board final {
        static constexpr uint64_t kPageSize = 4096u;
        static constexpr uint64_t kTop4GiB = UINT64_C(0x100000000);
        static constexpr uint64_t kDefaultLowRamLimit = UINT64_C(0x40000000);

        // 计算低/高 RAM（含 MMIO 空洞）、4 GiB 顶 ROM 与可选 NVRAM（紧邻 ROM 下方）布局。
        [[nodiscard]] static bool compute_layout(const pc_board_spec &spec, pc_mem_layout &out) noexcept;

        // 通过注入的宿主物理页写入回调将镜像拷贝至物理扩展区间 ext（统一经 resolve_page 支持连续 hpa、pages 数组与 page_at 回调）。
        [[nodiscard]] static bool load_image(const hv_phys_ext &ext, const void *img, size_t sz,
                                             host_phys_write_fn write_fn, void *write_ctx) noexcept;

        // 原子注册 PC 固件桩与可选的只读 ROM 写忽略区间；任一步失败时回滚本次已注册项。
        [[nodiscard]] static bool register_firmware(bus &b, uint64_t rom_base, uint64_t rom_size,
                                                    pc_firmware_state &state) noexcept;

        // 逆序注销本次注册的 ROM 写忽略区间与固件桩；仅在对应路由注销成功时清零状态位。
        // 全部路由完成注销且 state 不再活跃时返回 true，否则 fail-closed 保留未注销项并返回 false。
        [[nodiscard]] static bool unregister_firmware(bus &b, pc_firmware_state &state) noexcept;
    };

}  // namespace syle

#endif /* SYLE_VM_PC_BOARD_HPP */
