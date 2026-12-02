# PCI 自动发现和默认分配

设备分配位于通用 `hv/pci_passthrough.c`，不根据来宾操作系统选择设备。
当前 Windows 使用这一接口；后续来宾可复用同一发现、保留和映射流程。

启动时只读扫描 segment 0 的 256 条 PCI 总线，读取多功能位并枚举实际存在的
function，包括固件已配置的桥后总线。不修改宿主总线号，不把宿主桥直接呈现给
来宾。来宾仍使用扁平的 bus 0 拓扑，BDF 由分配器映射，最多 16 个设备。
槽位 0、1、2、3、7、31 保留给平台或已有虚拟设备。

默认尝试把设备分配给来宾，以下例外会通过 `PCI_PT.POLICY` 记录物理 BDF、
class 和原因：

- `host-storage`：当前宿主磁盘后端绑定的 xHCI 控制器。
- `host-bridge`、`host-platform`：桥、内存控制器、系统基础设备、处理器。
- `display-backend-required`：显示设备。当前仍保留宿主控制台，未实现通用 GPU 交接。
- `MSI-or-MSIX-required`：设备没有受支持的消息中断能力；暂不支持 INTx。
- `irq-capacity`：48 个宿主物理中断向量已分配完。
- `DMA-domain-unavailable`：无法从 DMAR 找到对应的 DMA 重映射单元，或设备使用未支持的 RMRR 保留内存。
- `capacity`：超过 16 个直通设备。
- `backend-probe-failed`：BAR 大小等后端检查失败。
- `guest`：后端接纳；只有随后出现 `PCI_PT.READY` 才表示整个分配成功。

VT-d 解析端点和桥的 DMAR scope 路径，为实际包含来宾设备的每条总线建立独立
context table。未分配 function 保持宿主 DMA pass-through。设备开始来宾 DMA 前
关闭 Bus Master；来宾通过 command register 启用。整个分配要求所有接纳设备都有
DRHD；无硬件 pass-through 能力时拒绝启用，以免切断宿主设备 DMA。

当前范围：segment 0、启动时枚举、单来宾。尚未支持 PCI 热插拔、非零 segment、
通用 GPU、INTx、RMRR 保留内存映射及完整 PCIe reset/isolation 分组。
本次没有改变系统磁盘来源配置；宿主使用其他磁盘后端时，需向分配层注册其控制器
占用，才能取代当前 xHCI 占用查询。

验证：`sh krnl/tests/pci_discovery.sh` 检查桥后设备、多功能设备、总线边界和 DMAR
多级路径；`sh krnl/tests/firmware_memory.sh` 检查内存映射回归。仍需裸机验证实际
设备驱动、中断和 DMA。

## 独立的只读发现清单

现在分配前先完成 `pci_inventory_build()`。结构定义在
`include/syle/pci_inventory.h`，保存 segment、BDF、厂商/设备 ID、class/revision、
header type、原始 BAR 值、桥总线寄存器，以及 MSI/MSI-X/PCIe capability 偏移。
发现阶段只有配置读取，不测 BAR 大小、不复位、不开启 DMA、不初始化 VT。

裸机后端通过 CF8/CFC 扫描 segment 0：先读 function 0 的 Vendor ID，存在时按
multifunction 位扫描其余 function。扫描完成后，将桥的 secondary bus 与设备
所在 bus 匹配，记录直接父桥；这是固件已配置拓扑的还原，不会重新分配总线号。
父桥有歧义时不猜测。Capability 链有边界及重复节点检查。

清单最多保存 128 个 function，另记录实际发现总数及截断标志。裸机清单截断时
停止自动分配，以免在拓扑不完整的情况下接管设备。日志 `PCI.SCAN` 和
`PCI.DEVICE` 在设备分配前输出。清单与之后的 `PCI_PT.POLICY` 是两个阶段。

Linux 模块通过内核 PCI 子系统获取已有清单，支持内核枚举到的多个 segment，
父桥使用内核记录。新增 `SYLE_IOCTL_PCI` 只读查询与 `syle-hostctl pci` 命令。
查询使用 PCI rescan/remove 锁和设备引用，不会绕开宿主驱动去直接访问 CF8/CFC。
返回的是一次枚举快照；BAR 与能力读取不保证与驱动的并发电源/配置变化原子一致，
不能把它当作后续直通的授权或资源预留。读取失败会报告 I/O 错误。

Windows 驱动尚未接入此清单接口。裸机尚未支持非零 segment 的 MCFG/ECAM 扫描、
PCIe 扩展能力/ARI、SR-IOV VF 创建或持续热插拔通知。

Linux API 依据：[PCI 驱动与配置空间访问](https://docs.kernel.org/PCI/pci.html)。


## BAR 与 MSI-X 后端

此实现接入裸机 Guest 的 BSP/AP 配置、MMIO 和端口 I/O 退出路径，尚未移植到
Linux/Windows 宿主模块。默认 Guest 自动尝试使用这些能力。

- 探测六个 BAR 槽位：关闭物理解码和 DMA 后探测、恢复原始值；64 位 BAR 同时
  探测高低两半，占用两个槽位。拒绝未分配、异常大小及物理地址重叠的资源。
- 来宾看到原始 BAR 类型和 prefetchable 标记；支持高低半部大小探测、地址写入，
  以及不存在 BAR 返回零。来宾地址变化不改写物理 BAR。
- 物理 MMIO BAR 可位于 4 GiB 以上；来宾低窗口为 `[0x80000000, 0xfeb00000)`。
  Windows 4 GiB 配置另支持 64 位 BAR 的 `[0x800000000, 0x1000000000)`
  高窗口，并在 ACPI PCI0 中声明。单 BAR 上限 512 MiB。
  I/O BAR 接纳来宾 `[0xc000, 0xe000)`，通过 IN/OUT 退出转换到物理端口。
- 页对齐、4 KiB 至 2 MiB 的 MMIO BAR 支持低窗口和高窗口的直接 EPT 映射，
  普通寄存器访问由 CPU 原生执行。MSI-X 表（包含未暴露项）及 PBA 覆盖的所有
  4 KiB 页保持未映射；同页普通寄存器仍走转发。更大的普通 BAR 在宿主地址
  2 MiB 对齐时使用大页。子页 BAR、未对齐 BAR，以及超过 2 MiB 的 MSI-X BAR
  仍整体转发，避免扩大设备访问范围。映射使用 UC、读写权限，禁止执行。
- 配置关闭 Memory Space、移动 BAR 或发生来宾地址冲突时，撤销旧映射，并由
  调用方完成共享 EPT 失效。全部资源地址有效后才允许物理 Bus Master。
- 暴露 MSI 和/或 MSI-X capability 链。MSI-X 每设备最多 8 项，全机共享 48 个
  宿主向量（0x50–0x7f，避开 0x80 系统调用）。虚拟 Table Size 如实反映配额。
  未暴露的物理表项保持 masked，来宾无法通过普通 MMIO 修改它们。
- Guest 表保存自己的地址、data、mask；物理表只写宿主 BSP 的 APIC 地址和已分配
  的宿主向量。支持 Function Mask、每向量 Mask、只读 PBA、待处理中断保留，以及
  不同表项的独立投递。MSI 与 MSI-X 模式切换时清理旧模式的软件待处理状态。
- 当前消息目的地支持 8 位物理 APIC ID、fixed/edge 中断。逻辑/广播目的地及其他
  delivery mode 不会直接写到硬件；不合规消息保持物理中断屏蔽。
- 陷入的 MMIO 支持现有解码器可验证的 long-mode MOV（1/2/4/8 字节）；MSI-X 表与
  PBA 使用对齐的 4/8 字节访问。支持受限 REP MOVS（默认 64 位地址，字节/字/双字/四字）；尚不支持其他字符串、SIMD、LOCK 类 MMIO 指令。

测试：`sh krnl/tests/pci_pt.sh` 覆盖实际配置/中断后端（模拟硬件），包括完整 BAR
探测恢复、64 位高低位、MSI-X BIR/范围/配额、表影子、掩码/PBA、跨设备路由和
关闭解码；`firmware_memory.sh` 验证实际 EPT 撤销不影响共享页表的其他 BAR。
另运行 `pci_discovery.sh`、`guest_mmio_mov.sh`、`firmware_mmio_memory.sh`。
Windows 4 GiB / 4 vCPU / host-parallel 构建通过；这些不是裸机设备驱动验收结果。

设备在探测/接管中途失败时可能保持 DMA 关闭；通用设备复位、失败后恢复原运行
状态及 GPU 交接仍是后续工作。NVMe 从物理盘启动也仍需要另行完成存储交接。

格式依据：[Linux PCI MSI/MSI-X 寄存器定义](https://github.com/torvalds/linux/blob/master/include/uapi/linux/pci_regs.h)。

2026-11-30 裸机回归：OVMF 在 GPA `0x800118000` 的 EPT read（qualification
`0x581`）曾因低地址 BAR 接纳和 MMIO 校验而失败。高窗口仅接受真实 64 位 BAR，
此前通过原物理 BAR 的宿主映射转发；2026-12-01 已扩展 EPT 映射器，支持
高窗口直接映射和 MSI-X 页排除。测试覆盖
该地址读写、页表 A/D 更新、地址证据不匹配及窗口外地址拒绝。新增
`PCI_PT.BAR` 日志记录 BDF、BAR 索引、guest 地址、大小及接纳/陷入状态。

后续裸机日志确认同一 NVMe（02:00.0）BAR 接纳成功，仍在同一读指令退出。
补充 2 MiB 大页叶项的 A/D 更新处理：此前仅 4 KiB 叶项支持 EPT 提前退出。
新增回归在旧实现上断言失败、修复后通过。裸机尚需验证该原因；失败日志现在
记录 MMIO 阶段（1=上下文、2=解码、3=页表证据、4=后端）及来宾页表项。

2026-12-01：裸机仍在相同 NVMe GPA 失败；此前失败诊断被 console_sample_quiet
过滤。失败诊断现在关闭采样/延迟输出，并在 BSP 总分发失败时记录上下文与页表。
诊断构建 /tmp/syle-pci-diagnostic-kvm 的 KVM 4 CPU Linux 验收通过（5 秒 idle、
持久化、暂停恢复、冷重建、释放和退出）。Windows 临时覆盖盘测试停在早期存储
探测，未验收通过。KVM 下 PCI 直通初始化被跳过，以上不能证明物理直通修复。
证据位于 efi/build/pci-kvm-validation；本轮未确认裸机直通根因。

Windows KVM 验证更正：此前“早期存储探测停住”的结论不成立。画面中的
DISPLAY.GOP 已位于存储探测之后；wait=off 串口在客户端连接前发出了管理菜单，
观察脚本等待丢失的菜单，未发送 create/start。重连后主动发送 c，并按 M2 ready /
M2 running 应答发送 s / a，Windows 已正常进入用户 Welcome 界面。

本轮 Windows 最终验收通过：KVM → Syle → Windows 11，4 GiB / 4 vCPU，
已经进入桌面，Win+R 成功打开运行窗口。内核 SHA-256 为
`afde5bf79e63630ef95a8eaa7360023d017f904ce79d9265d367689b2252607e`，
与 U 盘诊断版一致。截图、串口及启动命令见 efi/build/pci-kvm-validation。
此验证覆盖嵌套启动及桌面交互，未覆盖裸机 PCI 直通。

2026-12-01 上级页表 Accessed 修复：最新裸机诊断在 MMIO stage=3 拒绝，
PDPT=0x3fc23003，2 MiB PDE=0x800000083。根因是上级 A=0 仍被拒绝。
walk 现在收集最多四级 A 更新，仅写访问为最终叶项设置 D；地址、权限、EPT
证据和全部写入目标检查完成后才提交。嵌套映射逐项校验写权限，失败不部分更新。
原始失败复现程序在旧实现断言失败，新实现通过；回归覆盖 4 KiB/2 MiB、
祖先 A 缺失、只读拒绝、错误 GPA 和嵌套映射后续目标不可写。

2026-12-01 指令诊断：PCI_PT.INSTRUCTION_FAILED 将 stage=2 细分为 fetch、
decode、alignment，并记录实际 vCPU、fetched/fetch_short、逐字节指令、16 个
GPR、CR0/CR4/EFER/CS/RFLAGS。数据和 RIP 页表路径分别标记 data/instruction；
跨页且取指不足时另记录 instruction_next_page。decode 且 fetch_short=1 时，
仍可能是指令字节不完整，不能仅凭 decode 标签断定指令不支持。此版本仅增加
失败诊断，未扩展指令支持；构建、MOV 解码及 MMIO 页表回归通过。

2026-12-01 REP MOVS 修复：现场 cpu=1、RIP=0xfffff8035e5942c0，指令
F3 A5，RCX=4，RSI=0xfffff98898feb000，RDI=0xffff828b4fb1e698，
GPA=0x80011a000（NVMe 02:00.0 BAR0 + 0x2000）。取指完整，decode 拒绝。
新增逐元素 REP MOVS MMIO 转发：验证 MMIO 证据并准备单页 owned RAM 操作数，
每次仅访问一次设备，再提交 RSI/RDI/RCX，最后一次才推进 RIP。支持 DF 方向和
RAM→MMIO，仍拒绝跨页元素、地址大小/段覆盖、MMIO→MMIO 与不支持的前缀。
测试 pci_pt_string.sh 使用生产处理函数复现四个双字拷贝及中间寄存器状态，
并覆盖无效 RAM 无设备副作用、反向写和各宽度；MMIO 内存回归覆盖 RAM 权限及 A/D。

REP 修复版 KVM Windows 4 GiB / 4 vCPU 已进入桌面，Win+R 正常；
证据 /tmp/syle-pci-rep-evidence。内核 3ff38bdde48c8e9911d468e09a385f3e442cdc49b5e7e9227306058fa4d8c70b 已更新并校验 U 盘，裸机待复测。

2026-12-01 RTC 星期零值修复：裸机在 Windows 启动早期 EE / DX=0x71 /
CMOS index=6 / AL=0 被 set_calendar 拒绝。兼容策略将零作为未指定星期接受，
保留现有 weekday_offset 和 calendar_offset；读值继续采用 1..7，午夜正常递增。
已有 1..7 写入、只读配置、日期合法性及提交失败检查保持原语义。CMOS 回归
覆盖现场零值、读回、午夜进位、1..7 写入以及提交失败不改变星期状态。

RTC 修复版已通过 KVM Windows 4 GiB / 4 vCPU 桌面验证，证据位于
/tmp/syle-rtc-zero-evidence；内核 2b247e5674fdf81b18e7ceec15e40821458bd6ec1015a747eb666fb1c847dc0c，裸机待复测。

`PCI_PT.NATIVE` 记录原生映射范围及 MSI-X 拦截页；`native_bar_mask` 标识安装了
EPT 映射的 BAR。`trapped_reads/trapped_writes` 只统计陷入访问，不能用于推断
原生映射设备是否活跃。新增高窗口 PD 页纳入所有权跟踪、失败回收和最终释放。
