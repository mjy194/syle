# P2 主从 PIC 与 ELCR

## 修改前核对

基线为 `bb7b3e8a` 上的第六阶段工作树。保留已有的 ELCR 端口注册和保留位掩码，不移动或退役文件。

| 文件 | 已确认行为 | 修改边界 |
|---|---|---|
| `hvpp/vm/devices/pc_firmware.hpp` | 每台 VM 自有两片 PIC，记录 IRR、ISR、输入和 ELCR | 每片分开保存电平采样和待应答边沿 |
| `hvpp/vm/devices/pc_firmware.cpp` | ELCR 仅可读写，IRQ 输入和向量仲裁仅考虑主片，PIT 将 GSI 同时反馈到 PIC | 实现触发方式、级联、固定优先级和应答，分开 PIT 的 PIC 与 IOAPIC 路由 |
| `hvpp/tests/vm_pio_devices.cpp` | 覆盖 ELCR 端口掩码与注销 | 增加 IRQ 输入、应答、EOI 和 PIT 路由回归 |
| `krnl/hv_host_mach.cpp`、`krnl/hv_host_smp.cpp` | 宿主将主片 EOI 次数转给 LAPIC，按 `has_pending_irq` 与 `pop_irq` 注入 | 保持接口与每次级联仅一次主片 EOI 的约定，不修改宿主 |

## 触发与应答

边沿输入在低到高时锁存，降到低电平、屏蔽和重复高电平均不清除锁存。应答清除已选边沿，服务期间的新边沿可等待 EOI。电平输入的 IRR 跟随引脚，EOI 后仍有效则可再次应答。写 ELCR 切到电平时立即采样当前输入，切回边沿时等待下一次上升。IRQ0、1、2、8、13 的触发位只读。

两片均使用固定优先级。主片 IRQ2 专供标准 PC/AT 级联。ICW3 配置匹配时，从片可应答请求驱动主片 IRQ2。主片屏蔽该线时仍能读到级联请求。从片向量被选中时两片分别按自身 AEOI 配置更新 ISR，手动模式下两片均需 EOI。宿主只接收主片手动 EOI 计数。此处没有实现优先级轮换或伪中断周期。

PIT 直接锁存主片 IRQ0，独立脉冲送到 ACPI 配置的 IOAPIC GSI。`sh hv/tests/vm_io_contracts.sh` 通过 PIO 端口与虚拟引脚覆盖上述行为，并核对默认 GSI 2 和重映射 GSI 11 的投递。

## PIC 到 LAPIC 的 AEOI 桥接复核

| 路径 | 修复前行为 | 调整 |
|---|---|---|
| `pc_firmware`、`krnl/hv_host_mach.cpp` | PIC 应答后只传向量，主片自动应答信息丢失 | 在 PIC 确认前将向量和主片 AEOI 一起交给 BSP LAPIC，拒收时保留请求 |
| `vlapic`、`vcpu.cpp` | 事件注入成功后 `pop_irq` 总会置 ISR | AEOI 单独等待同样的优先级仲裁，接受时只消费该请求，保留所有普通 ISR 与 TMR |
| `krnl/hv_host_smp.cpp` | 并行子轮只消费主片手动 EOI 计数 | 维持手动应答接口，AEOI 不生成手动 EOI 或 IOAPIC 回调 |
