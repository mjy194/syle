# 历史 OVMF 运行器

这里保存正式 `hv/runtime/firmware_runtime.cpp` 之外的阶段性固件实验。它们不属于正式 M2 源集；对应的 `experiments/efi-make/firmware-ovmf-*.mk` 历史构建片段已在 `hv_refactor`（基线 `4e66b522` 之后）退役，正式构建统一使用 CMake（`cmake/uefi_runtime.cmake`）。

| 运行器 | 实验范围 | 历史构建片段（已退役） |
|---|---|---|
| `firmware_ovmf_observe.c` | 基础固件观察 | `firmware-ovmf-observe.mk` |
| `firmware_ovmf_apic_observe.c` | xAPIC 寄存器访问 | `firmware-ovmf-apic.mk` |
| `firmware_ovmf_clock_observe.c` | 固定时钟配置 | `firmware-ovmf-clock.mk` |
| `firmware_ovmf_irq_observe.c` | 隔离的中断注入实验 | `firmware-ovmf-irq.mk` |

这些运行器保留各自的状态、限制和失败处理，不作为新的正式实现来源。共享 CPU、设备与指令辅助模块仍位于 HV 公共源码区；它们也服务正式运行器，不能随这些入口一起归档。

缓存实验位于相邻的 `cache/`，quiet 及其适配片段位于 `quiet/`。本轮验证覆盖上述四个对象的 freestanding 编译，未重跑完整历史镜像链接或 Guest。旧构建若在自动生成的 `.d` 文件中保留搬迁前路径，需要清理对应目标的过期依赖文件。
