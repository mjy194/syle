# krnl 架构与补丁分析

> 历史审计记录。当前职责和文件见 [内核清单](krnl-inventory.md) 及 [HV 类图](../../hvpp/docs/hv-classes.md)。以下文件数、补丁判断、路径及验证只描述原审计时期。已退役的源码路径以文本保留。

## 目标与证据范围

内核依据 CPU 架构、设备接口和显式虚拟机配置提供行为。Guest OS 身份及某个镜像恰好执行的指令序列，不应成为通用指令和设备语义的前提。不同虚拟硬件配置可以有不同能力，暴露的能力必须与实现一致。

本轮对整个目录建立了 [1281 个文件的逐文件清单](krnl-inventory.md#历史审计快照)，统计包含当前工作区尚未提交的修改。清单记录文件大小、构建显式引用、直接 include 引用数、M2 同路径覆盖和复核线索。该清单完成了目录覆盖；逐项行为正确性和全部补丁的历史原因仍待追查。

## 全目录职责地图

| 文件族或目录 | 当前承载的内容 | 后续审查问题 |
|---|---|---|
| entry、runtime、main、memory、paging、arch | 内核入口、异常、页表和物理内存 | 主入口中的诊断分支如何退出正式启动路径 |
| guest_control、ring3、user_elf | 管理 ABI、Guest 生命周期和用户态装载 | 生命周期与硬件资源所有权是否统一 |
| vmx、vcpu、linux_vcpu、linux_guest | VMX 操作、vCPU 保存恢复、退出分发、直接 Linux 引导 | 区分操作系统装载协议与可复用的架构执行机制 |
| firmware | OVMF 执行、虚拟硬件、时钟、管理适配、观测和补丁 | 按实际设备与资源职责重新归属 |
| linux 的其他文件 | CPU、MSR、页故障、设备模型及版本化探针 | 逐项核查 Guest 身份、固定地址和已暴露能力 |
| nested、typed、domain、cache、ad | 嵌套 VMX/EPT、映射所有权、缓存属性和一致性 | 区分模型、运行实现与历史验证入口，保留并发与失效语义 |
| smp | 宿主多核、IPI、缓存与嵌套测试组合 | 宿主 CPU 与 Guest vCPU 的状态边界 |
| lapic、ioapic、pic、pit、guest_irq 等 | 中断控制器与计时设备 | 重复模型、事件注入和设备状态提交是否一致 |
| virtio_blk、PCI、VT-d | 虚拟块设备、实际存储后端、设备直通和 DMA | 当前未提交的开发改动需单独追踪依赖 |
| tests、根目录 review_test、文档契约 | 单元验证、阶段性证明与说明 | 测试是否验证设备语义，是否仅重现固定样本 |
| m2/platform/krnl | 平台覆盖、并行调度、Windows 中断等 | 45 个文件中 26 个有根目录同路径版本，需明确唯一实现来源 |

## 已确认的补丁与实现缺口

| 编号 | 证据 | 判断与已知原因 | 合并或修改方向 |
|---|---|---|---|
| P01 | `linux_pf_guard.c (hv/linux_pf_guard.c)` 的 lpfg_inject | 硬编码 RIP 0x19737f5、IDT 0x1979050、CR3 0x1991000，以及四次指定地址的缺页。注释明确为诊断围栏。该实现绑定固定镜像执行轨迹。历史 Make 的恢复目标引用它。 | 归入历史诊断清单；追踪后续 guard 版本及实际调用者，正式路径采用通用地址翻译和异常注入语义。 |
| P02 | `firmware_cmos_rate_same.c (hv/firmware_cmos_access.c)` 的 fcrs_write | 只放行 OUT DX,AL、端口 0x71、索引 10 和值 0x26 等组合。M2 构建显式链接。该函数以推进 RIP 完成事务。 | 查清已有 RTC 状态中该值为何可以视为幂等，再统一到 CMOS 寄存器写入；审查其他频率、位组合与定时器影响。 |
| P03 | `firmware_irq_lvt_same.c (hv/firmware_irq_lvt.c)` 的 fils_write | 固定 GPA 0xfee00320、32 位写和值 0x20020。M2 构建显式链接，实际 M2 调用后续 mask 版本，详见第二轮。 | 查明 LVT 当前状态、重复写条件与计时器效果，归入 LAPIC 寄存器模型；保留失败后的隔离处理。 |
| P04 | [linux_debug_disabled_contract.txt](../../krnl/linux_debug_disabled_contract.txt) | 契约明确只实现禁用断点时的 DR 初始化，缺少活动断点、#DB、GD 以及完整 DR 保存恢复。契约同时明确没有 RIP 白名单。 | 属于不完整实现，依据架构补齐调试状态及异常语义，合并到 vCPU debug 子系统。 |
| P05 | `firmware_pci_probe.c (hv/firmware_pci_probe.c)` | 合成只读 i440fx 发现头，没有 BAR；命令寄存器表示解码关闭。 | 属于有限设备模型。追踪它与正式 PCI 配置空间、直通路径的关系，再决定整合或保留为显式平台配置。 |
| P06 | `linux_pf_v5.c (hv/linux_pf_v5.c)`、linux_cpu_v7/v8 等 | 文件头明确为重建的固定输入探针，版本命名反映逐阶段恢复。 | 与 P01 一并建立版本替代关系及验证用途，移出正式内核职责后保留可复现入口。 |

P02、P03 的首次故障日志、对应固件版本及为何选择这些常量，尚未从提交记录逐项还原。现有代码足以确认限制条件，但不足以证明全部历史动机。对 P04、P05 应记录能力缺口，避免将所有受限实现都当作 OS 补丁。

## 结构性补丁来源

M2 构建将源树复制后再覆盖同路径文件。[构建器](../../m2/build.py) 与 `M2 源文件列表 (cmake/M2.cmake)` 共同决定实际实现，单读 krnl 根目录无法还原运行路径。

M2 的 firmware_ovmf_quiet_observe.c 通过文本 include 组合磁盘、宿主并行、AP、嵌套和管理代码。firmware_managed.inc 使用所在翻译单元的共享状态。拆分应先定义 VM、vCPU 和设备实例的资源所有权与提交接口，再搬迁函数。

SYLE_M2_WINDOWS 分支须逐段审查。ACPI 拓扑、虚拟硬件配置和调试观测可以因配置不同；同一个硬件接口在相同状态下的语义应统一。不能仅按宏名批量删除。

## 逐步追因与修复顺序

1. 用实际构建对象及 include 依赖补齐清单，明确基础镜像、M2 Linux、M2 Windows 与历史实验的调用路径。文件未被直接列入 CMake 不等于无用。
2. 逐项建立补丁记录，保存首次引入提交、故障输入、当时缺失能力、当前命中路径、后续替代实现、对应测试和退出条件。
3. 优先核对当前 M2 仍链接的 P02、P03，再核对 CPU/MSR、异常注入、MMIO 解码和设备写入中的同类限制。
4. 为每个需要修改的行为明确架构或设备语义，再用多组输入和异常路径验证，覆盖不同 Guest 对同一硬件接口的使用。
5. 合并重复状态与实现后再迁移目录、删除已被替代的代码，并验证原有构建配置。

目前补丁已在分析清单中单列，源码尚未搬迁。物理迁移需要先确认调用及构建关系，避免把仍参与正式镜像的行为丢失。

## 第二轮追因结果

### P02 RTC 的限制来自两层策略冲突

最早可见引入提交为 `157e094`（Checkpoint Syle M2 guest boot and firmware work）。该提交同时保存了以下行为。

- `linux_rtc.c:lrtc_io` 已允许向寄存器 A 写回 0x26，向 B 写回 2。
- `firmware_cmos.c:fcr_io` 在调用底层前拒绝除清除 shutdown byte 之外的所有数据端口写入。
- `firmware_cmos_rate_same.c:fcrs_write` 单独接受 A=0x26，并完成 RF/RIP 提交，保留 RTC 全部状态。
- `tests/firmware_cmos_rate_same.c` 明确验证原 fcr 拒绝 A26、补丁接受 A26。

因此，这个补丁直接补偿的是上层固件适配器的限制。底层也仍是固定频率模型，读取 A 恒定为 0x26 加 UIP，周期计算固定为 1024Hz。移除上层限制只能解决重复拦截，不能完成可编程 RTC。

当前 M2 的 `firmware_cmos_port` 仍调用该补丁。Windows 分支另外允许日历和寄存器 B 的部分写入，体现出同一 RTC 接口沿 OS 配置继续增加例外。RTC 模型还应统一索引锁存、寄存器 A/B、日历格式、更新时间、周期/闹钟事件与 IRQ 状态。实现时需核实设备规范，不能只把拒绝条件删除。

合并需要保留现有补丁的 RF 处理、VMCS 写失败后禁止恢复、重入防护，以及时间推进的准确时点。原补丁刻意不推进 RTC 时间，底层 lrtc_io 会推进时间与 status C，二者不能直接替换后认定等价。

`64e6055` 将补丁中的固定内存值 7 改为 FCMI_ABOVE16_HIGH，说明该写入路径还携带与 RTC 操作无直接关系的固定内存布局前提。应把平台内存描述验证放在初始化边界。

### P03 LVT 的替代关系与当前缺口

修正第一轮的调用判断：M2 构建列出 `firmware_irq_lvt_same.c`，但当前 M2 分发调用 `film_write`。根目录 observer 在 SYLE_FIRMWARE_DISK 下也调用 film_write，其他配置才调用 fils_write。

- `157e094` 引入可见的 same-value 实现，只接受 0x20020，成功后保留计时器状态。
- `dc1e774`（Complete milestone 2 UEFI disk boot and Ring3 guest lifecycle）引入 mask 实现，增加 0x30020，并调用 fti_mask 改变屏蔽状态。
- 当前 M2 在 fiap_mmio 拒绝对 0xfee00320 的访问后转入 film_write。
- 日志仍打印 LVT_same_result，名称已经滞后于实际实现。

共同根因是 IRQ owner 使用固定向量与固定周期。firmware_irq_apic 读取 LVT 时返回这两个常量之一，初始计数返回 10000000。mask 补丁只增加屏蔽位控制，仍不能表达任意向量、模式和重装计数。

已有 `lapic_timer.c` 提供 LVT、初始计数、分频及不同初始化模式，是整合时必须审查的候选。整合需核对 IRQ owner 中 pending、in_service、reserved_expirations 与设备计时状态的关系，明确哪个状态负责决定到期和注入。不能把现有两套状态同时保留为独立真值来源。

### 历史证据与测试边界

Git 最早可见记录为大批量 checkpoint，不能从提交标题还原最初触发故障的镜像和日志。LVT 头文件仍写着 run18 的真实值未知，因此当前证据支持“为固定模型增加受限写入处理”，不足以证明某次特定 OS 启动只能写该值。

RTC 与 LVT 现有测试验证固定值接受/拒绝、状态保持和提交失败隔离。它们适合保留为回归用例，但不构成完整设备语义验证。后续补齐模型需要覆盖多种合法寄存器值、指令编码、时间变化和中断状态组合。

下一批追查对象为 firmware_cmos_index_read、firmware_cmos_alarm_read、firmware_cmos_valid_write，以及 fiap_mmio 到 film_write 的事件提交链。先完成同一设备内的限制清单，再确定统一接口与源码迁移方案。


## RTC 与 LVT 合并进度

六条补丁实现已收敛为两个源文件。RTC 通过 fcr_access 的操作类型选择索引读取、闹钟读取、速率写入、有效位写入，共享状态验证和提交代码。LVT 通过 firmware_irq_lvt_write 的 allow_mask 参数区分历史固定配置与允许屏蔽操作的配置。

原有独立实现文件和头文件已经移除，运行调用方及六组回归测试使用统一入口。测试验证 RF/RIP 部分提交失败、重入、保持设备状态、屏蔽期间的 pending 行为。Windows 四 vCPU/SMP 配置构建通过。

该阶段保留固定寄存器值与已有失败语义。下一阶段需要补齐设备状态模型，不能把合并完成视为设备行为已经通用化。
