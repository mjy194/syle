# HV 重构进度与完成依据

## 当前实现入口

第三阶段的 [所有权与验收记录](../../hvpp/docs/hv-design.md) 涵盖物理 PCI 操作退役、逐映射授权、VMX 进入回滚、Nested 恢复与双域隔离。[宿主聚合](../../krnl/tests/linux_host_contracts.sh) 包含故障注入和模拟入口。另用 [KVM 长模式实验](../../experiments/m4-linux-kvm/run-long64.py) 验证 Linux L1 启动和恢复 L2。下方历史记录的未验证项对应各自版本。

| 关注点 | 现行职责与路径 |
|---|---|
| 构建 | [M2 构建器](../../m2/build.py) 复制源码，平台覆盖限定在 EFI 与内核。核对 [UEFI 运行时](../../cmake/uefi_runtime.cmake) 和 [HV 源码清单](../../hvpp/CMakeLists.txt) |
| 生命周期 | [VMM](../../hvpp/vmm.cpp) 协调管理操作，[Machine](../../hvpp/mach/umach.cpp) 通过 [内核桥接](../../krnl/hv_host_mach.cpp) 完成装配与拆除 |
| 域与页表 | [domain](../../hvpp/hv/domain.cpp) 保留 VP 槽与执行保护。[slat](../../hvpp/hv/slat.cpp) 管理根和视图。[vmem](../../hvpp/vm/vmem/vmem.cpp) 管理 Guest 区域，借用 `domain::slat_view` |
| 执行与调度 | [VM](../../hvpp/vm/vm.cpp) 选择软件 vCPU，负责 INIT/SIPI 路由。[vp](../../include/hv/vp.hpp) 暴露通用执行接口，[Intel VP](../../hvpp/hv/vmx/vp.cpp) 和 [嵌套执行](../../hvpp/hv/vmx/vp_nested.cpp) 管理硬件状态 |
| 多核与设备 | [session](../../hvpp/hv/vmx/session.cpp) 对应物理核。[通用 worker](../../krnl/cpu/workers.cpp) 管理派发和回执，宿主保留 [并行轮次](../../krnl/hv_host_lifetime.hpp)。[PCI 模块](../../krnl/devices/pci/) 管理物理设备和 DMA 映射 |

现行接口以 [HV 类图](../../hvpp/docs/hv-classes.md) 和 [设计规范](../../hvpp/docs/hv-design.md) 为准。构建、软件运行和物理验证的证据应分别记录。

## 内核服务的现行位置

- [CPU 服务](../../include/krnl/cpu.hpp) 的 [物理 APIC 和延时](../../krnl/cpu/cpu.cpp)、[拓扑发现](../../krnl/cpu/cpu_topology.cpp)、[AP 启动与上线](../../krnl/cpu/ap.cpp) 各自独立。原生操作边界见 [ap_native.hpp](../../krnl/cpu/ap_native.hpp)。
- [内核入口](../../krnl/boot/main.cpp) 注册后端。[Ring 3](../../krnl/user/ring3.cpp) 在管理程序入口前完成条件启用。系统调用和返回的汇编边界见 [ring3_entry.S](../../krnl/user/ring3_entry.S)。
- [宿主执行上下文](../../krnl/io/host_context.cpp) 与 [i8042 物理端口](../../krnl/devices/host_i8042.cpp) 属于内核。虚拟设备的来宾可见行为通过 [设备适配](../../krnl/hv_host_devs.cpp) 与物理服务衔接。

## 历史迁移日志

> 以下各节保留原阶段的文件名、接口、测试数据和计划。文中“当前”“正式”“剩余工作”均按该条记录的时间理解。

目标包含构建归属、实例生命周期、宿主服务边界、退出与事件提交、设备语义和历史分支清理。各项均需验证实际运行路径。

| 工作项 | 当前证据 | 剩余工作 |
|---|---|---|
| HV 自主管理构建 | HV 自行声明基础和 M2 源码/选项；M2 禁止 HV 源码覆盖 | 跨模块的平台配置仍由装配层提供 |
| 实例与生命周期 | hv_instance 管理准入与失败排空；VM 持有内存、BSP/AP、调度、nested 与部分设备；CPU 会话有独立 VMCS 释放 | 实际后端仍限单 VM；剩余全局设备/回调、VMCS 重绑定/迁移、CPU 池及完整按需生命周期 |
| 宿主服务接口 | 内存、日志、管理上下文、APIC/拓扑及 AP 栈/异常/启动通过公开头调用内核 | AP 下线与资源复用、物理设备/调试/时钟依赖；现有分配器约束仍在 |
| 退出及事件提交 | BSP/AP IRQ/NMI 共用 event_commit；nested 写入 VMCS02 成功后才转交待处理事件 | 完整 L2 进入凭据、vectoring、退出恢复及设备副作用提交尚未统一 |
| 设备语义 | RTC/LVT 重复访问合并、可编程 BSP LAPIC 状态收敛、PM 显式配置 | 受限设备模型、固定值和 Guest OS 分支仍需逐项补齐语义 |
| 实现来源和历史代码 | 正式运行实现已单一化，历史 quiet 入口归 experiments | 其余探针隔离和被替代路径清理仍未完成 |

下文按迁移顺序记录证据，较早章节中的“剩余工作”和验证范围属于当时状态；现行职责见本文开头。

## 当前构建与内存边界验证

Windows 四 vCPU/SMP 配置迁移前后共有 146 个编译单元，逐单元比较编译定义、包含路径和编译选项，无差异。固件 ROM 汇编转由 HV 目标持有。

基础镜像和 M2 默认配置构建通过。采用当前工作树重新准备的 Windows 四 vCPU/SMP＋嵌套配置构建通过。编译通过只证明链接与编译配置，嵌套 Guest 的运行结果仍需独立验证。

宿主 PMM 测试通过。生产页表权限检查的 123 个用例和物理别名封闭测试通过。公开头文件保留既有服务的所有权、CPU/中断条件、不可逆映射操作及回收限制；初始化接口留在内核私有头文件中。

## 固件 VM 状态归属

`core/firmware_vm.h` 将 Guest 内存与 PCI/PM、平台标识、RTC、fw_cfg、PIC 状态归入同一 VM 对象。基础及 M2 quiet 执行入口和共享片段已改为访问该对象；当前仍由静态单 VM 实例持有，尚未支持多个固件 VM。

RTC 的四类受限访问共用一个失败/重入 guard。索引读取测试增加从提交回调重入其他三类访问的覆盖，确保跨操作重入也会隔离失败。其他设备、vCPU、宿主 CPU 和 nested 状态仍需继续归属。

本轮迁移曾因脚本遗漏数字 token 损坏源码，已从迁移前构建快照及基础版本恢复，并重新迁移。对 27 个受影响文件逐一比较数字、字符串和注释，确认保留；基础版本路径调整另行保留。M2 默认及 Windows 四 vCPU＋宿主并行＋nested 配置均重新构建生成镜像成功；四组 RTC 测试和 HV 实例生命周期测试通过。本轮没有验证 Guest OS 完整启动。

## BSP/AP 执行状态统一

`core/firmware_vcpu.h` 定义共同的 `firmware_vcpu_execution`，持有 native 寄存器/入口状态、FX/MSR 保存恢复状态和回调。基础及 M2 BSP 使用该对象，M2 AP 嵌入同一类型；nested 的 L1 指针、并行运行路径及 native 回调反查 AP 的偏移同步调整。底层 native 汇编布局未修改。对象绑定后必须保持地址稳定，执行中或 host_dirty 时禁止复制、重置或迁移。

这是执行状态归属步骤，尚未完成纯 Guest 状态和宿主临时恢复状态的分离。`lvh_context` 仍同时拥有 VMXON 与 VMCS，VM/vCPU 全生命周期及 nested 所有权也仍需继续拆分。

验证：M2 默认和 Windows 四 vCPU＋宿主并行＋nested 均生成镜像；27 个迁移文件的数字、字符串、注释保持不变。lvs 保存恢复 29 个故障点、原生 FX 往返、固件 VMCS 128 个初始化失败点及清理保留、Guest 会话停止/重启和失败恢复测试通过。测试不包含真实 VM-entry 或 Guest OS 启动。

## VMX 宿主处理单一来源与停用阶段

固件及直接 Linux 引导共用 `vmx_host_read_caps`、`vmx_host_capture`、`vmx_host_program_return`，内部契约在 `arch/x86/vmx/host_state.h`。当前函数实现暂留 `linux_vcpu_host.c`，后续再迁入架构目录。原两套能力读取和宿主校验函数逐字比较一致；VMCS 返回字段写入顺序保留。

删除 M2 的 `linux_vcpu_host.c/.h` 覆盖：覆盖版无独有行为，只缺少正式实现的可选分配角色及清理屏障。M2 和基础构建现共享这一宿主实现，其他 M2 覆盖尚未消除。

新增 `lvh_quiesce` 将停用会话与释放控制页分开。成功停用保持 VMXON/VMCS 页面所有权，重复停用不执行 VMX 指令；`lvh_close` 在停用后执行原有释放流程。测试覆盖保留页面、拒绝带残留页面重新 open、重复停用及随后 close。该接口仍停用整个 CPU 会话，尚不支持保留 VMXON 时独立拆卸多个 VMCS。

验证：两套 host 模型的 128 个 open 故障点、清理失败保留、地址别名隔离及 Guest session 测试通过；移除覆盖后重新构建 M2 默认及 Windows 四 vCPU＋宿主并行＋nested，均成功生成镜像。未进行硬件 VM-entry/Guest OS 启动验证。

## VMXON / VMCS 资源记录分离

`arch/x86/vmx/resources.h` 定义宿主 CPU 的 VMXON 页面及 active 状态，以及 vCPU 的 VMCS 页面、EPT 引用和 detached 状态。`lvh_context` 组合这两个对象，运行路径、AP/nested 页面比较及测试夹具均引用实际所属对象，无旧字段镜像。

`lvh_detach_vmcs` 完成 VMCLEAR 和 INVEPT，保留 CPU 的 VMXON 状态及页面所有权。只有两步都成功才记录 detached；失败仍保留资源供重试。后续 `lvh_quiesce` 不重复已完成的脱离操作，只执行 VMXOFF。新增测试覆盖保持 VMXON、重复脱离、两步失败后重试、随后停用和释放。

这仍是现有组合会话向独立生命周期迁移的一步：detach 后禁止原地重新进入；重新绑定/迁移协议、多个 VMCS 的注册与排空，以及 VMXON 期间独立回收 VMCS 尚未完成。调用者必须排除共享 EPT 的执行及异步访问，单个 VMCS 脱离不代表整个 VM 或其他 VMCS 已停止。

M2 默认和 Windows 四 vCPU＋宿主并行＋nested 构建通过。两套 VMCS 初始化失败矩阵、清理失败保留、地址别名隔离和 Guest session 测试通过。硬件启动验证仍待完成。

扩展验证：`linux_host_contracts.sh` 在控制台项因默认 EFI 头文件目录缺失而停止；此前项目全部通过。设置现有构建依赖的 EFI_PREFIX 后，控制台及其后续 resume、基线 fixture、managed-run、Guest 内存遍历检查全部补跑通过。整套验证未执行真实 VM-entry。

## 每 CPU active VMCS 集合

原 native backend 只记录 current VMCS，无法检查切换后仍 active 的其他 VMCS。`arch/x86/vmx/active_vmcs.h` 为每个 `lvb_context` 增加登记集合：VMPTRLD 成功后登记，VMCLEAR 成功后移除，VMXOFF 要求 current 为空且集合为空。失败指令不提前提交集合变化。AP/nested 使用相同 backend 回调，已有清理路径经过登记移除。

当前集合有明确的软件容量：每 CPU 128 个 active VMCS，满时在新 VMPTRLD 前拒绝；重复加载已有页面不消耗槽位。这是 native backend 的准入限制，不取决于 Guest OS。集合只记录本 CPU 成功加载的页面，不能替代分配所有权、跨 CPU 排他或迁移协议；这些边界仍待后续统一。

新增 `hv/tests/active_vmcs.sh` 并接入宿主契约入口，覆盖非当前状态保留、未提交预留、独立 CPU、容量及槽位复用。描述符校验、两套 host 初始化/清理模型、Guest session 测试通过。M2 默认及 Windows 四 vCPU＋宿主并行＋nested 构建生成镜像成功。当前未通过真实硬件验证 native 指令与集合的运行一致性。

## M2 实现来源收敛

19 个原来只存在于 M2 的实现文件移入 hv，包含 AP、宿主并行、nested、HPET、MSR 切换和观测片段；逐文件与迁移前快照比较，内容字节不变。测试中显式源码引用同步更新。

删除 11 个过时覆盖：firmware_apic_guard.c/.h（仅注释差异），linux_guest_memory.c/.h、linux_guest_session.c/.h、linux_guest_dispatch.c/.h、linux_guest_manager.c/.h、linux_guest_startup.c。正式版本包含可选分配角色、清理接口、时钟服务/诊断；默认定时片保持 2^28，M2 未启用的可选能力保持关闭。

剩余 13 个覆盖仍有行为、声明或诊断配置差异：console/disk observer、quiet 主入口、MMIO 内存 .c/.h、observer_stack.h、pause.h、PCI probe、PIIX PM .c/.h、PM timer .c/.h、native vCPU。它们仍需逐项合并，M2 复制覆盖机制尚未完全取消。

验证：M2 默认及 Windows 四 vCPU＋宿主并行＋nested 均构建生成镜像。Guest 内存遍历与 session、PMU 事务、Windows MSR 切换、PS/2、PCI REP MOVS 测试通过；PCI 测试补齐拆分后缺失的 hv 头文件搜索目录。

## native / MMIO 共用实现

合并并删除 native vCPU、MMIO .c/.h、诊断栈和 PAUSE 头文件共 5 个覆盖。native 同时保留并行 CPU 异常槽、XSAVE/PMU 路径、原有时钟读取接口、DR6 偏移断言与初始值；并行和扩展状态的编译配置分支仍在，尚未完成基于能力的统一。M2 的诊断栈深度以 HV 目标的 FOS_MAX_FRAMES=8u 表达，基础默认 4 帧。

MMIO 使用统一的取指、地址遍历、A/D 更新、nested 与高地址设备访问实现。测试夹具改用指定字段初始化，避免依赖配置相关结构布局。PAUSE 映射失败测试按真实取指映射次数逐项注入，适配同页批量取指。

合并中确认并修复高地址 CR3 诊断越界：原来用 table/4096 直接索引分段 RAM 数组，UBSan 在新增用例报告 index 1048577 超出 uint64_t[1048576]。改用 fwm_ram_index 后，该用例及基础、nested、高 PCI 地址测试通过。扩展配置的 MMIO 测试启用 UBSan 并在错误时停止。

M2 默认及 Windows 四 vCPU＋宿主并行＋nested 构建成功。native CPL3 拒绝/精确异常修复/用户 FX 往返，PMU/MSR 事务，PAUSE、诊断栈、VARS/CODE 和 PCI REP MOVS 检查通过。仍需硬件入口和 Guest OS 完整启动验证。剩余 8 个覆盖集中在 quiet/console/disk 运行适配及 PCI/PM 设备。

MMIO 扩展回归：29 个直接引用该实现的脚本全部通过。同步修复两处 freestanding 编译测试的旧 krnl 路径和 PAUSE 扩展测试的旧 overlay 路径。HLT 用例按真实配置分别验证基础模式拒绝 NXE、扩展模式接受 NXE，并继续拒绝未支持的 EFER 位；此前扩展测试误用了基础 walker。保留了原生 MG_HOST_CLOCK 分支的独立编译检查。

## PCI / PM 单一实现与设备配置

删除 PCI probe、PIIX PM .c/.h、PM timer .c/.h 共 5 个 M2 覆盖。PCI 枚举能力仍由明确的构建选项选择；新增测试验证完整发现配置中，枚举写入不会改变身份、打开 IO/MEM/BME 或制造 BAR。

PM 设备以 `fpm_features` 接收 SCI 控制、timer IRQ、S5 支持及 S5 类型；`fpp_features` 同时描述平台声明的未占用探测端口。初始化复制配置，基础 API 保持仅 timer 的默认配置。设备源码不再引用 SYLE_M2_WINDOWS 或 SYLE_FPM_SCI_CONTROL。M2 机器装配显式选择原有能力，平台 ACPI 描述必须与所选 S5 类型一致。

关机请求仍按原有事务顺序发布：时间采样保留，设备/GPR 变化在 RIP 写入成功后提交。新增回归覆盖 RIP 写失败不发布 poweroff、8 种 S5 类型、错误类型和不支持位拒绝、能力组合校验、配置拷贝及实例隔离。基础和完整 PM 测试不定义 Guest OS 宏。

M2 默认及 Windows 四 vCPU＋宿主并行＋nested 镜像构建通过；PM timer、PIIX 事务、PCI 基础及完整发现配置测试通过。实际 Guest 关机及 SCI 路由仍需运行验证。M2 剩余三个覆盖为 quiet 主入口、console 片段、disk 片段。

## HV 源码覆盖机制已取消

正式运行入口迁入 `hv/runtime/firmware.c`，正式 console/disk 片段归属 hv。原基础 quiet 入口及其 console、disk、persistent 片段归档到 `hv/experiments/quiet`，历史 Make 配方显式引用该目录。M2 的 HV 覆盖目录已删除，构建器仅允许 efi/krnl 平台装配覆盖，遇到 HV 等额外覆盖目录立即拒绝。Windows ACPI 仍由平台工具显式生成数据片段。

逐文件比较确认正式入口及历史源码仅调整 include 路径，正式 console/disk 内容与迁移前 M2 版本字节相同。两种 M2 实际构建源树中的 runtime 文件与仓库完全相同，旧根目录入口不存在。默认及 Windows 四 vCPU＋宿主并行＋nested 镜像生成成功；历史基础 quiet 入口独立 freestanding 编译成功，完整历史镜像未验证。实例生命周期、active VMCS 和 PM 事务测试通过。

这完成了 HV 实现来源的收敛，不等于运行后端重构完成：runtime 仍包含共享状态与文本片段，CPU/VM/vCPU 完整所有权、跨 CPU 绑定、公共宿主服务、统一事件提交及设备能力模型仍有剩余工作。

## vCPU 模式状态归属

CR0/CR3/CR4/EFER 与 IA-32e 模式影子统一放入 `firmware_vcpu_execution.mode`。BSP 不再持有独立全局模式变量，AP 不再在外围结构中另存模式字段。nested 的 L1 模式引用、AP INIT、模式提交、分页同步、停止状态哈希和释放后的初始化均访问所属 vCPU 对象。native 子对象和汇编偏移保持不变；AP 外围结构的 C 布局发生变化，native 回调继续通过 offsetof 反查所属对象。

迁移前后逐文件反向替换比较通过：除字段路径、旧声明和重复清零外，其余代码、常量、日志及注释完全一致。默认 M2、Windows 四 vCPU＋宿主并行＋nested、运行时 vCPU＋宿主并行＋nested 三种配置均生成镜像。CPU 模式、DE 模式转换、active CPU DE 和固件 VMCS 初始化/失败回收测试通过。

历史 quiet 入口同步适配，关闭 console/disk/persistent/managed/graphics 的独立 freestanding 编译通过；直接套用当前 M2 磁盘配置会遇到历史磁盘片段缺少 persistent_irq/vrwt_irq 声明的问题，未将其视为完整历史配置验证。未执行真实 VM-entry 或 Guest OS 启动。LAPIC、事件、nested 和宿主恢复现场的完整对象化仍需继续推进。

## 可编程 LAPIC 的 vCPU 所有权

AP 的 guest_apic 与原 firmware_smp.bsp_linux 移入各自的 `firmware_vcpu_execution.lapic`。IPI/MSI 入队、NMI 待处理位、定时器与优先级选择、INIT、并行唤醒和诊断均访问所属 vCPU 的 bank。BSP bank 原来包含在 firmware_smp 的停止哈希内，迁出后显式加入哈希；AP bank 仍包含在 firmware_aps 中。新域初始化随 execution 清零，保留现有 INIT 和 handoff 时机。

本次仅改变状态归属。固件受限模型 active_apic.device.apic 与 Windows 路径 windows_irq.lapic 仍保留；其交接语义尚未统一。具体待审查点：firmware_lapic(0) 在 Windows IRQ 激活后返回 windows_irq.lapic，但主执行循环的 IMCR/PIC 连接判断仍读取原 bsp_linux bank 的 SVR 和 LINT0；linux_lapic_register 也用 bank 地址区分 SVR 计数。直接让这些 bank 共用存储会改变既有行为，下一步需验证连接与交接语义后消除重复状态。

迁移反向比较确认除字段路径、旧声明和新增 BSP 哈希外无其他代码变更。默认 M2、Windows 四 vCPU＋宿主并行＋nested、运行时 vCPU＋宿主并行＋nested 构建通过。Guest APIC 寄存器/优先级/EOI/定时器、IRQ window、定时器 session import 宿主测试通过。尚未执行真实 VM-entry 或 Guest OS 启动。

## BSP 运行期 LAPIC 单一状态

进一步检查完整控制流后确认：Windows IRQ 激活时，主循环进入和退出都选择 win_irq 路径，绕过 disk_pic_before/disk_pic_after；读取另一 bank 的 pic_connected 不参与这条活动路径。运行时多 vCPU 的 idle PIC 收尾分支属于当前非 Windows 配置，构建器拒绝 Windows 与 runtime-vcpus 组合。因此此前发现的是重复状态与易误读依赖，尚无证据表明其已经导致 Windows PIC 投递错误。

删除 windows_irq 内嵌的 LAPIC，所有引用统一到 bsp_execution.lapic；firmware_lapic 不再依据 OS 分支选择 BSP bank。Windows 的交接准入、定时器转换、TPR shadow 同步、IOAPIC 路由和事件提交顺序保持原实现。BSP LAPIC 在所有配置下显式纳入停止哈希，修正单 vCPU Windows 配置迁移后可能遗漏覆盖的问题。通用 LAPIC 寄存器路径的 BSP SVR 写计数以 CPU ID 判定，诊断不再依靠不同 bank 的地址区分。

Windows 单 vCPU、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 均构建成功。Guest APIC、IRQ window、timer session import、CPU 模式及 GS 提交、Windows MSR 保存恢复、PS/2、PMU 宿主测试通过。未执行真实 VM-entry 或 Guest OS 启动。

仍未统一的部分是固件阶段 active_apic 的受限 bank、其独立计时器 owner 和运行期 bank 的交接；TPR 还存在显式同步。消除 Windows bank 并不表示 Windows 编译分支、事件模型或固件/运行期设备语义已经全部统一。

## 运行期 TPR 的单一来源

Windows 交接之后，CR8 模拟直接读写 bsp_execution.lapic 的优先级，MMIO、nested CR8 和硬件 TPR shadow 回读不再同步退役的 active_apic bank。win_irq_before 删除从固件 bank 覆盖当前 TPR 的操作。交接之前的 CR8 仍使用固件 bank，交接复制仍保留；硬件 shadow 与活动 LAPIC 的必要同步保留，RF/RIP 成功之后发布模拟 CR8 写入的顺序保持不变。

新增 hv/tests/runtime_priority.sh，接入 linux_host_contracts。由于生产入口尚是共享文本片段，测试提取实际 win_irq_before/win_tpr_readback 函数，用宿主 I/O mock 配合真实 guest_apic 模型执行。活动 bank TPR=0x80、退役 bank TPR=0、待处理中断=0x50 时，旧代码覆盖优先级并暂存中断，回归断言失败；修改后正确保持屏蔽。反向优先级差异、shadow 回读隔离、事件写入失败保留 IRR、成功暂存不提前消费 IRR 也通过。该证据验证新的状态来源契约，不构成已有 Guest 启动故障的复现，也不覆盖真实硬件 shadow 时序。

Windows 单 vCPU 与四 vCPU＋宿主并行＋nested 构建通过；现有 CR8 读写（含失败路径）与 guest_apic 模型测试通过。整套宿主契约未在本轮重跑，未执行真实 VM-entry 或 Guest OS 启动。固件/运行期计时器和事件交接仍待统一。

## 固件 LAPIC 交接准备单一实现

新增独立编译单元 vcpu/lapic_handoff.c，Linux 与 Windows 运行适配共用 firmware_lapic_prepare_handoff。统一检查 session/owner 就绪、失败/忙状态、未完成的 entry/event、PIC/window 外部事务、mask/pending/ISR/reservation、时间原点一致性和单位转换溢出。所有拒绝均保留输入与目标状态。

准备阶段复制 LAPIC 寄存器 bank，以 owner 的绝对 deadline_bus 转换计时相位，使用统一的可编程周期计时器初始化。fag_valid 原本要求固件 bank 的普通 timer 计数、deadline、period、last_now 等处于空闲，实际运行倒计时由独立 owner 持有；因此不再保留两套不同的 timer 初始化代码。交接仍依赖固定 firmware timer 配置，尚未实现通用可编程固件计时器。

该函数只准备状态，不能单独证明交接完成：VMCS/TPR shadow 设置、指令提交、运行模式发布以及失败后的禁止重入仍由现有调用方负责。旧 owner 继续 masked，未伪称已完成退役或回收；后续还需统一交接的完整事务。

hv/tests/lapic_handoff.sh 已接入宿主契约入口，覆盖 14 类拒绝条件、状态保留、别名拒绝、非 timer 寄存器完整保留、截止时刻前后 masked 周期相位及溢出拒绝。新测试与 runtime_priority、原 timer session/import 测试通过。默认 M2、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 构建通过；最终补充的 event gate 也在三套构建中重新编译链接。未执行真实 VM-entry 或 Guest OS 启动。

## BSP/AP 固定中断的共同提交边界

vcpu/event_commit.c 统一可编程 LAPIC 的退出后提交，BSP Windows 与 BSP/AP 通用路径均调用该接口。原实现先 guest_apic_accept、后清 VM-entry 信息；清理失败会提前消费 IRR。现在先校验调用方提供的真实 host-safe exit 证据和原有保守 reason/vectoring 条件，在局部副本计算 IRR→ISR/TMR 变化，成功清理事件字段后才发布副本。

每个 firmware_vcpu_execution 持有 busy/failed guard；清理失败或回调重入使其失败状态保持，禁止该接口重试发布。调用方收到失败仍按既有路径停止/隔离，保留的软件 pending 不代表允许重新注入。BSP guard 纳入停止哈希，AP guard 包含在 AP 对象哈希中，生命周期随执行对象清零。

测试覆盖无真实安全退出、失败 entry reason、有效或超宽 vectoring、越界/非 pending vector、清理失败、递归回调、成功 level IRQ 的 IRR/ISR/TMR 提交，以及 vector 2 的既有 NMI 确认行为。清理回调执行期间断言 pending 仍保留，失败后再次调用不会再次写硬件。测试与 runtime_priority、lapic_handoff 均通过；三种 M2 配置构建通过。

此接口尚未统一所有事件：NMI 仍在既有 staging 路径预留，nested 转发仍有自己的提前消费路径，PIC/异常和 vectoring 恢复也仍待整合。它不凭输入布尔值证明硬件结果，调用方的 CPU/VMCS 绑定、真实退出和宿主恢复证据仍是必须满足的契约。未执行真实 VM-entry 或 Guest OS 启动。

累计回归：设置现有 GNU EFI 依赖目录的 EFI_PREFIX 后，本轮完整运行 linux_host_contracts.sh 成功（退出码 0），包括新增三组测试以及末尾控制台、管理程序、baseline fixture、managed-run 和 Guest 内存遍历检查。该套件明确为 host-only，不包含真实 VM 或固件执行。

## vCPU NMI 预留与确认

event_commit 增加 nmi_reserved，BSP/AP 的原生 NMI staging 共用 vcpu_event_stage_nmi。调用方验证 NMI blocking 和空 entry slot 后，写入事件成功才将 pending 转为本 vCPU 的预留；写入失败或重入保持 pending 并使 guard 失败。预留与后来到达的 pending 分开，退出确认只在硬件事件字段清理成功后释放预留，不清除新 pending。

vector 2 的确认必须匹配预留，普通固定中断也不能消费 NMI 预留。无真实 entry、无效退出证据或清理失败时保留预留并停止；后续重试不得再次写入。AP 在 entry 前的其他准备步骤失败时，预留仍归 vCPU，随失败域的实际 teardown 回收，不能当作已经交付。

事件测试新增暂存写失败/重入、无预留确认、错误事件确认、第二次 NMI 到达、失败 entry 与清理失败后的预留保留。runtime_priority 直接提取生产 win_nmi_before，覆盖 blocking 时不预留、解除 blocking 后 staging、随后退出清理；通过 mock 硬件字段与实际事件模块运行。event_commit、runtime_priority、lapic_handoff 测试通过。Windows 单 vCPU、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 构建通过。本轮未重复完整宿主套件，未执行真实 Guest。

剩余事件边界包括 nested 的 L1/L2 转发与提前消费、固定中断的显式 staging 记录、PIC/异常统一和 vectoring 恢复。当前 NMI 模型仍采用串行的 pending 布尔值合并语义，不提供异步并发入队保证。

## 固定中断与 NMI 共用暂存槽

vcpu_event_commit 将 NMI 专用预留标记推广为 vector：0 表示空，2 表示 NMI，32..255 表示固定中断。BSP/AP 固定中断的 VM-entry 写入通过 vcpu_event_stage_irq 完成：验证当前选中的 LAPIC 向量，写入成功后登记，IRR 保留到真实退出确认。IRQ/NMI 不能覆盖同一槽，确认必须与登记向量完全匹配。

失败 entry、暂存写失败、清理失败和回调重入继续要求停止/隔离，不能靠后续写入成功恢复。测试增加无记录确认拒绝、越界/非选中/优先级阻塞的 staging、IRQ/NMI 槽冲突、失败记录保留以及生产 win_irq_before 在失败后拒绝重试；成功场景使用新的测试域，未把清 guard 当作运行期恢复手段。event_commit、runtime_priority 和 lapic_handoff 测试通过。

默认 M2、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 构建通过。当前原生 BSP/AP 固定中断和 NMI 的 staging/receipt 都有 vCPU 所有权；nested 虚拟事件槽、PIC/异常路径和 vectoring 恢复仍独立，尚未完成整个 HV 的事件统一。未执行真实 VM-entry 或 Guest OS 启动。

## nested LAPIC 选择与 VMCS02 转交分离

原 nested_win_l2_interrupt 在计算 entry_event 时已清除 NMI pending 或 guest_apic_accept，随后 VMCS02 写入仍可能失败。现选择阶段保留 LAPIC 事件，独立 arch/x86/nested/lapic_transfer.c 先计算候选状态，成功写入 VMCS02 后才发布消费结果。BSP 统计也移到写入成功后。写入失败保留软件事件，调用方仍停止嵌套域；即使回调返回失败，也不能假定硬件未被部分修改并直接重试。

这是 LAPIC 到 VMCS02 入口槽的所有权转交，不是真实 L2 投递确认。现有 nested_reentry_event、nested_save_exit、失败 teardown 继续承担入口/vectoring 状态的保存、转发和回收。将这些路径与原生 staging/receipt 统一仍是剩余工作；没有把 VMCS 写入成功当成 VM-entry 成功。

新增 nested_lapic_transfer 测试，提取实际生产选择和转交适配函数，配合真实 LAPIC 模型验证 BSP/AP、IRQ/NMI、失败写入保留、成功 IRQ 的 IRR/ISR/TMR 转换、NMI 转交、L1 pin 截获、L2 blocking 和非法事件编码。旧生产 selector 在选择后状态不变断言失败，新代码通过；该测试证明原选择阶段的提前消费，不构成真实 Guest 中断丢失的运行复现。

新增测试接入宿主契约入口，与 event_commit/runtime_priority 测试通过。默认 M2、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 构建通过。未重跑完整宿主套件，未执行真实 VM-entry 或 Guest OS 启动。

## 日志、中断入口与 CPU 恢复槽的公共宿主边界

新增 include/syle/host_log.h、host_interrupt.h、host_cpu.h。39 个 HV 文件不再包含 krnl/arch/x86_64/exceptions.h；日志能力与异常帧、IDT/TSS 初始化分开。PCI 直通使用公共日志与中断入口声明，不再维护测试专用 extern。linux_vcpu_native 仅为 AP 恢复槽引用 host_cpu.h，不再包含 smp_cpu.h 的启动记录、AP 故障结构和 ACPI 依赖。

中断 API 明确为 BSP IDT 的原始入口桩安装：调用方保留向量、排除更新期间的投递、维持代码驻留，桩负责寄存器保存/IRETQ 和中断确认；它不提供 AP IDT 更新、向量分配或注销排空。恢复槽指针归内核，借用于固定 AP、IF=0 的串行 native fixup，不能当作通用异常恢复或跨 CPU 资源。日志接口说明共享状态的串行要求及无交付确认。函数符号与实现未改变，当前仍为静态链接宿主服务。

基础 CMake、M2 默认、Windows 四 vCPU＋宿主并行＋nested 均构建通过。PCI BAR/MSI-X 与 REP MOVS、native 精确修复矩阵/CPL3 拒绝/用户 FX 往返、宿主控制台/串口 mock 测试通过。搜索确认 HV 无私有 exceptions.h 引用。此次头文件收窄不等于完整宿主隔离：firmware_host_parallel 仍包含 SMP 启动片段，物理设备与管理上下文的私有依赖也仍需拆分。未验证真实硬件中断注册或 Guest 启动。

## 宿主执行上下文切换归内核

移除 HV 两处未使用的 ring3.h 引用。固件管理适配与直接 Linux 管理适配不再分别实现 CR3/DS/ES/SS 切换，而调用 include/syle/host_context.h 的进入/退出服务。当时的硬件实现为 `host_context.c`，现见 [host_context.cpp](../../krnl/io/host_context.cpp)，原可注入测试模型迁入 krnl/io/host_context_model.h；hv/managed_host_context.h 已删除。HV 仍负责在服务失败时按原路径 fail-stop，以及固件路径的 AP quiescent 检查。

公共契约要求固定 BSP、IF=0、两套已有页表对服务代码/调用方/栈/保存区具有相同映射，作用域内不访问用户指针；退出必须验证当前 supervisor root 和选择子后恢复精确调用者状态。它不提供调度或任意地址空间切换。返回保存区只转移单一作用域所有权，不能复制出两个可退出的活动作用域。状态机算法经类型名归一化比较保持不变。

基础 CMake、M2 默认及 Windows 四 vCPU＋宿主并行＋nested 构建通过。原上下文模型测试与实际 prepare 片段的拒绝/进入/恢复测试通过；片段测试同步修复旧 HV include 搜索路径和旧 host.active 字段。历史 Make 公共对象集增加宿主服务对象，但未验证完整历史镜像。没有进行真实 CR3/段选择子切换或 Guest 启动验证。

## 物理 APIC 与 SMP 启动辅助服务

HV 的 firmware_host_parallel 不再包含 krnl/cpu/smp_boot_platform.inc。旧 `host_smp_boot.h` 与 `host_smp_boot.c` 当时提供物理 APIC 的 base/ID、初始化、EOI、IPI 发送，以及启动延时、受 boot-map 约束的物理读取和 trampoline 归属检查。内核继续复用原有私有平台片段，HV 只保留显式 host_apic 上下文和服务调用；移动后的 APIC 实现经参数/符号归一化比较保持不变。

接口没有暴露任意 MSR 读写。调用方仍须事先准入 APIC 模式、提供已映射的 UC 寄存器页、串行化本 CPU 的 ICR 写入。send 成功不表示 AP 已上线。启动延时保留原 8254 tick 单位和 TSC/PIT 算法，只适用于串行 BSP 启动，不能当作调度时钟。内存读取与 trampoline 归属检查分别保留原有属性要求，不混同映射与可执行性证明。

新增 host_smp_boot mock 测试并接入宿主契约，覆盖 xAPIC ID/TPR/SVR/EOI、IPI 目的地和命令、ICR 忙超时保留、跨页范围读取、越界/溢出/零长度拒绝和 trampoline 属性/对齐。默认 M2、Windows 四 vCPU＋宿主并行＋nested、非 Windows 运行时 vCPU＋宿主并行＋nested 构建通过。历史 Make 公共对象集同步新增宿主服务，完整历史镜像未验证。

仍待拆分的是 ACPI 拓扑准入、AP 启动记录/私有表、INIT/SIPI 顺序及上线/失败资源保留的完整宿主生命周期；HV 当前仍引用 smp_acpi.h 与 smp_cpu.h。本步没有验证真实 x2APIC MSR、PIT/TSC 延时、AP 上线或 Guest 执行。

## 宿主 CPU 拓扑准入

旧 `host_smp_topology.c` 当时提供 `host_smp_discover`，统一检查当前 APIC 模式、读取 BSP 标识、调用 ACPI/MADT 解析器并验证物理 LAPIC 地址一致性。输出仅包含复制后的 CPU 标识和物理 APIC 信息，失败不改变调用方输出。正式 HV 运行入口使用公共 `host_cpu_topology`，不再直接包含 `smp_acpi.h` 或调用解析器。CPU 容量定义迁入公共 `host_cpu.h`，内核解析器与 HV 使用相同构建容量。

验证：新增服务测试覆盖错误模式、解析失败、地址不一致、空拓扑、xAPIC/x2APIC、单 CPU、容量截断和失败输出保留；原有真实 ACPI 解析器测试同时运行。默认、127 AP 和自定义 7 AP 三种容量均通过 UBSan 检查。M2 默认、Windows 四 vCPU＋宿主并行＋nested、运行时四 vCPU＋宿主并行＋nested 均成功生成镜像。未执行真实 VM-entry 或 Guest OS 启动。

此步骤只收拢拓扑准入。HV 仍通过私有 `smp_cpu.h` 使用 AP 启动记录和异常状态，负责 trampoline 装配、INIT/SIPI、上线等待及执行邮箱；物理 AP 生命周期尚未归回内核。

## 下一阶段状态归属检查点

以真实固件后端为对象化入口，而非继续增加与执行后端分离的管理对象：

| 当前存储 | 目标归属 | 必须保留的约束 |
|---|---|---|
| runtime 的 firmware_vm 与各设备静态状态 | VM | DMA、设备队列及共享 EPT 未排空时不得释放 |
| bsp_execution 与 firmware_aps 的 execution | 各 vCPU | native 回调地址稳定；host_dirty 时不得重置 |
| backend、ops、host 与 fmp_cpu 中对应字段 | 宿主 CPU 执行上下文与 vCPU VMCS 分别持有 | VMCLEAR/INVEPT/VMXOFF 按所属 CPU 执行，失败保留资源 |
| nested_contexts、nested_current | vCPU 的 nested 状态与本次执行绑定 | L1/L2 VMCS 和映射不能被其他 CPU 同时使用 |
| firmware_managed.inc 的 fmg | VM 管理及控制台队列 | generation、停止哈希、未完成清理跨请求保留 |
| fmp_aps 的物理栈、上线和故障记录 | 内核 AP 生命周期 | 先有停止/排空凭据，才允许回收 AP 可访问内存 |

迁移应沿创建、运行、停止、释放的一条完整路径推进。仅把静态字段装进结构体仍不足以证明实例隔离；需要显式传递所属对象，随后验证失败回收、重建和真实执行路径。

## 物理 AP 启动协议归回内核

旧 `host_smp_start.c` 当时负责 INIT assert/deassert、两次 SIPI、8254 单位延时和有界上线等待。HV 按 CPU 调用公共 `host_smp_start_ap`，保留原有诊断与 VMX 执行邮箱。原发送顺序、延时参数和 2000 次等待边界保持；新接口在发送前拒绝非法 trampoline、xAPIC 目标编号及已上线/已有故障的记录，避免直接重复启动。

接口区分发送阶段失败与等待失败。任何发送后的失败都不提供 AP 停止凭据，调用方必须保留 trampoline、栈和上下文；上线成功仅代表 AP 初始化发布完成，不代表 VMX 已启用。原来 HV 中失败后保留静态资源并终止启动的路径继续有效。

新增启动序列测试逐个注入七个发送/延时步骤失败，检查没有后续发送；覆盖等待延时失败、故障发布、超时、最后一次等待上线以及参数拒绝，使用 UBSan。Windows 四 vCPU＋宿主并行＋nested 和运行时四 vCPU＋宿主并行＋nested 构建通过。

trampoline 装配、AP 栈/故障记录和 CPU 初始化仍由 HV 调用私有 SMP 接口。此处完成的是物理启动协议的归属，完整宿主 CPU 服务和按需启用生命周期仍需后续实现。

补充验证：设置现有 EFI_PREFIX 后，完整 `krnl/tests/linux_host_contracts.sh` 在当前工作树通过，覆盖此前事件提交、nested LAPIC 交接、宿主上下文和新增 SMP 服务检查。日志为 `/tmp/syle-hv-host-services-contracts.log`；此套检查明确不执行 QEMU、固件或真实 Guest。

## AP 栈与启动记录的内核所有权

该阶段新增的旧接口为 `host_ap.h` 和 `host_ap.c`。内核持有 AP 的稳定栈、故障记录、上线标志、启动尝试状态和入口上下文，装配 trampoline，并在调用 HV 执行入口前安装本 CPU 异常表。HV 的 `fmp_cpu` 只保留不透明句柄，通过借用的栈顶编程 VMCS，通过 acquire 查询上线和故障信息。物理 AP 初始化、启动页装配和不可逆 AP-start 标记不再由 HV 调用内核私有接口。

正式并行入口移除 `krnl/cpu/smp_cpu.h`。这也暴露了 runtime parallel/nested 通过该头间接获得 SMP_AP_LIMIT 的依赖，已将两个片段改用公共 HOST_AP_LIMIT。VMX 会话、执行邮箱、AP 本地 CR0/CR4 配置和 IPI 回调仍属于现有执行适配。

当前服务明确只有一次性 bootstrap group：启动准备可能保留部分资源，成功和失败的启动尝试均不能再次发送 INIT/SIPI。没有 AP 下线、栈回收或复用接口；这保留了原静态资源的失败安全行为，不能作为已实现完整按需 CPU 生命周期的证据。

新增宿主测试覆盖独立且对齐的栈、VMCS 借用栈顶、异常初始化先于执行回调、故障发布与读取、上线发布、一次性启动、准备和映射失败后保留、失败不发布句柄，以及 IPI 回调转交。测试使用真实服务实现与模拟的硬件边界，未执行真实 AP 入口或 VM-entry。

验证结果：Windows 四 vCPU＋宿主并行＋nested、运行时四 vCPU＋宿主并行＋nested 均构建成功。新增 host_ap 测试及既有 host_smp_start、host_smp_topology、host_smp_boot 测试通过。完整宿主契约套件上次通过发生在本次 AP 资源迁移之前，本次仅重跑上述相关检查；真实 AP/Guest 启动仍未验证。

## AP 入口的宿主初始化

内核 AP 入口现在依次安装异常表、设置原有 CR0.MP/CR4.OSFXSR/OSXMMEXCPT 控制位、初始化物理 LAPIC 并核对 APIC ID，然后调用 HV 入口。控制寄存器操作保持原读改写顺序和位掩码；原生操作当时放在 `host_ap_native.c`，AP 句柄复制拓扑中的 APIC 模式和已准入物理映射信息。HV 入口只安装执行邮箱的 IPI 回调、发布准备完成并处理虚拟化任务。

测试增加严格初始化顺序、xAPIC/x2APIC 配置传递、身份不匹配拒绝进入 HV，以及入口回调意外返回后的停机路径。既有 AP 所有权、启动序列和物理 APIC 寄存器测试通过；Windows 与 runtime 两种四 vCPU＋宿主并行＋nested 镜像构建成功。此处的原生 CR0/CR4 指令仅经构建检查，未在真实 AP 上验证。

## VM 管理状态与控制台上下文

`core/firmware_control.h` 定义每 VM 的生命周期记录、generation、停止快照和控制台队列，嵌入 `firmware_vm.control`。原 `firmware_managed.inc` 的独立静态 fmg 对象已移除；队列重置只清理队列索引和计数，保留生命周期及资源所有权记录。BOOT_PERF 代数日志同步引用 VM 所属状态。

管理后端注册传入实际 VM 地址，send/recv/space 回调通过 context 操作对应 VM 的队列。实际执行后端仍有其他全局资源，prepare/start/stop/release 因而明确拒绝其他 VM 上下文；通过检查后使用传入 VM 的管理状态。这是逐步消除全局隐式状态的边界，不代表固件运行已支持多 VM。

队列收发、输出、peek/consume 和重置使用显式 control 对象。保留原 16 字节 RX、4096 字节 TX 容量及错误码；设备未接受输入时不 consume，输出满时不改变队列，后端失败后仍允许读取已有输出。新增测试提取生产回调，验证两个独立上下文、空/满与失败准入、环形队列回绕、计数，以及重置不清除 generation/owned。测试和既有实例生命周期测试通过。

本轮 M2 默认、Windows 四 vCPU＋宿主并行＋nested、运行时四 vCPU＋宿主并行＋nested 构建通过。第一次构建发现新准入检查与声明同行触发 misleading-indentation 警告，拆行后重新构建全部通过。未执行真实 Guest 启动，完整宿主套件未在此次管理状态迁移后重跑。

## 执行管理调用链显式传递 VM

固件 RAM 准备、AP VMCS 准备、运行初始化、运行批次、输入消费、失败标记、停止快照和 fresh-domain 重置现在接收 `struct firmware_vm *`。管理入口将注册时的同一对象贯穿创建、启动、暂停/恢复和释放路径；这些函数内部的内存、设备及管理字段访问改为所属对象。单 VM 准入检查保留，因为 VMCS、vCPU 数组、调度、设备回调和诊断仍有执行层全局依赖。

以迁移前成功构建的源码为基线，对两个改动文件逆向归一参数与字段路径后逐字比较一致；没有改变运行分支、常量、日志、硬件操作顺序或失败回收规则。控制台上下文测试、实例生命周期测试及 M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 构建通过。没有真实 Guest 启动证据。

## BSP 执行对象归入 VM

`firmware_vm.bsp` 持有原独立静态 bsp_execution 的 native 寄存器、FX/MSR 状态、控制寄存器模式、LAPIC 和事件提交记录。显式 VM 管理调用链使用 `vm->bsp`，其余尚未对象化的运行适配通过现有单 VM 引用；没有增加字段镜像或别名宏。fresh-domain 重置只重置该 VM 的 BSP 对象，保留原静止和清理前置条件。历史 quiet 入口及共享片段同步调整访问路径。

对 19 个迁移文件逆向归一字段路径、移除旧独立声明并还原测试夹具后，内容与迁移前逐字一致。native 内部结构、汇编偏移和 AP container-of 布局未修改。测试覆盖运行时优先级、nested LAPIC 交接、事件提交、LAPIC handoff、VM 控制台及 native 精确异常修复/CPL3 拒绝/用户 FX 往返；M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 均构建成功。

AP 数组、VMCS/宿主 CPU 绑定和其他设备仍有全局存储。VM 对象在 native 回调绑定后须保持地址稳定，不能复制或整体清零。历史完整镜像、真实 VM-entry 和 Guest OS 启动本轮未验证。

## AP vCPU 集合归入 VM

`core/firmware_ap.h` 持有原 AP vCPU 类型，`core/firmware_capacity.h` 统一现有容量规则，`firmware_vm.aps` 拥有 AP 数组。VMCS 页面记录、执行状态、虚拟 LAPIC、计时器及退出缓存随各 AP 保留。创建、快照、运行和释放路径使用传入 VM 的集合；并行协调与设备适配中尚未传参的路径暂通过现有单 VM 对象引用，不再使用独立的全局 AP 数组。

退出字段缓存长度由明确的 26 项常量描述，运行入口的实际 VMCS 字段表通过静态断言核对，避免类型依赖入口中一个尚未声明的数组。BSP/AP 数量计算沿用原配置规则，未扩大软件能力范围。

验证：从迁移前源码抽取旧 AP 类型，与新类型在普通多 vCPU、Windows＋host-parallel、runtime SMP＋host-parallel 三种配置下比较 sizeof、对齐及所有字段 offsetof，均相同，包含 native 回调 container-of 使用的 execution.native 偏移。优先级、事件提交、LAPIC handoff 和 nested LAPIC 测试通过；M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 均构建成功。真实 VM-entry/Guest 启动仍未验证。

剩余共享状态主要包括 firmware_smp 调度/中断路由、nested 上下文、宿主 VMX 会话和多组设备适配。数组迁入 VM 后仍须保留地址稳定及清理确认约束，尚不能移除单 VM 执行准入限制。

## VM 调度与中断路由状态

原 firmware_smp 静态对象迁入 `firmware_vm.smp`，类型位于 `core/firmware_smp.h`。定时器积压、ICR、ELCR/IMCR、handoff 和协调器游标属于 VM；vCPU 数量、当前服务 AP、BSP halted/reported 状态也迁入 VM 字段。原 runtime 默认 vCPU 数量、Windows host-parallel 的启动前零值及 selected AP=1 均保留。

管理调用链通过传入 VM 更新上述字段。其余执行适配和 FW_CPU_COUNT 宏仍使用当前单 VM 对象，CPU 运行绑定及 nested 状态尚未完成对象化。暂停哈希只替换字段路径，保留原 HASH(smp) 和 BSP halted 的范围，没有把新的协调字段混入旧停止快照。

验证：从迁移前入口抽取 SMP 类型，与新类型在普通多 vCPU、Windows host-parallel、runtime parallel＋nested 三种配置下比较大小与所有字段偏移，均相同。运行时优先级、nested LAPIC 和控制台上下文测试通过；默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 镜像构建成功。真实 Guest 运行仍未验证。

## Nested 上下文归入 VM 与静态镜像体积修复

`core/firmware_nested.h` 声明现有 L1 上下文与容量规则；`firmware_vm.nested` 持有数组，current 指针和 enabled 状态也归 VM。数组仍按 L1 vCPU 编号索引，pointer subtraction、parked VMCS、VMCS02 和 composed EPT 的布局及回收顺序保持。显式管理调用链使用所属 VM；其他 nested 适配仍引用当前单 VM，不能据此宣称已支持多个并发 VM。

检查 ELF 时发现上一轮调度状态的非零静态初值使整个 VM 大对象进入 .data：Windows 镜像从约 4.6 MiB 增至 11 MiB。改为后端绑定成功后、AP 启动和管理请求前设置 selected AP、vCPU 数量与 nested current；VM 本体恢复 BSS。当前 ELF 符号表将 firmware_vm 标为 b，Windows 镜像回到约 4.6 MiB。新安装测试从生产代码提取入口，覆盖绑定失败不改变字段、成功后的初值和拒绝重复安装，三种配置通过。

旧/新 nested 类型在普通、Windows host-parallel、runtime host-parallel＋nested timer＋clock trace＋debug 三种配置下大小及主要成员偏移一致。nested LAPIC、运行时优先级、控制台上下文、实例生命周期和安装测试通过。M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 均构建成功。本轮没有真实 VM-entry/Guest OS 启动验证，nested 运行绑定、事件完整提交及设备状态仍需继续重构。

## BSP/AP 共用宿主 CPU 会话类型

`core/firmware_cpu.h` 的 `firmware_cpu_session` 组合 native backend、操作表和现有 host context。BSP 用一个静态会话，宿主 AP 的 fmp_cpu 各自嵌入相同会话；ops.context 继续借用各自 backend 的稳定地址。Guest VM 对象不持有这些物理 CPU 会话。原 lvh_context 仍同时包含 VMXON 与主 VMCS，独立 VMCS 绑定/迁移生命周期尚待拆解。

迁移只改变存储组合与字段路径，没有合并 CPU 的 active VMCS 集合，也没有改变 VMCLEAR、INVEPT、VMXOFF 或控制页释放顺序。15 个文件逆向归一后与迁移前逐字一致，包含历史 quiet 入口的同步适配。BSP 与 AP 均不得复制或移动已绑定会话，关闭失败仍保留所有成员。

验证：128 个固件 VMCS 初始化失败点与清理保留、host 别名隔离、Guest session 停止/重启/释放屏障、active VMCS 集合，以及运行时优先级和 nested LAPIC 测试通过。M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 构建成功；Windows ELF 维持约 4.6 MiB。历史完整镜像和真实硬件 VM-entry 未验证。

## VMCS 控制页可先于 VMXON 独立释放

新增 `lvh_release_vmcs`：在所属 CPU 上完成 VMCLEAR 和 INVEPT 后释放主 VMCS 控制页，保留 VMXON 状态及页面。分离后的 detached 凭据在释放失败时保留，重试不重复已成功的硬件操作；成功后 VMCS page=0，CPU 仍 active。后续 quiesce/close 根据 detached 凭据直接执行 VMXOFF，再释放 VMXON 页面。

固件 BSP 和 AP 释放路径已接入此操作，前置条件仍是停止远程执行、关闭相关 nested/AP VMCS 及排空设备访问。新的释放时序有意允许主 VMCS 页在 VMXOFF 前归还，故不能用于要求 VMXOFF 后屏障才能释放该页的调用方。原 `lvh_close_with_barrier` 和直接 Linux Guest session 的清理顺序未改变。此接口不释放 Guest RAM，不证明其他 VMCS 已停止，也不支持在保留 VMXON 时重新创建或迁移 VMCS。

两套真实 host 模型增加独立释放、重复调用、clear/invalidate/free 失败保留、allocator 重试不重复硬件操作、释放后 VMXOFF 失败保留 CPU 页、拒绝重新 open 和 quarantine 不释放检查。两套各 128 个初始化故障点、别名隔离、Guest session 清理屏障与 active VMCS 集合测试通过。M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 构建成功。实际 VMX 指令运行和 Guest 启动仍需验证。

## 当前工作树的完整宿主回归与运行环境检查

近期 VM/AP/nested/CPU 会话迁移及独立 VMCS 释放接入后，设置现有 EFI_PREFIX 重跑完整 `krnl/tests/linux_host_contracts.sh`，退出码为 0，日志 `/tmp/syle-hv-current-contracts.log`。该套件覆盖新的安装、AP 服务与清理状态机，以及既有事件、设备、控制台和 Guest 内存检查；它明确不执行真实 VM-entry。

运行环境检查：`/dev/kvm` 不存在；以 TCG 请求 `max,+vmx` 时 QEMU 明确报告不支持 CPUID VMX 位，探测进程已由 timeout 结束。当前环境不能提供真实 VMX 回归证据，不能用宿主套件通过替代硬件验证。仍可继续完成对象边界和语义重构，真实 Guest 验证需要具有可用 VMX/KVM 的运行环境。

hv/README.md 与本文件顶部状态表已按当前代码重写，区分已经落地的归属、保留的单 VM/一次性 AP 限制，以及仍未完成的工作。此前章节保留为历史迁移证据。

## HPET 设备模型与执行适配分离

新增 `devices/hpet.c/.h`，由 `firmware_vm.devices.hpet` 持有计数器、比较寄存器、timer 0 和配置。设备模型通过初始化参数选择 timer 0 IRQ 能力，不包含 Guest OS 编译分支，也不依赖 VMCS、宿主时钟或 IRQ 路由。M2 装配仍按原配置选择能力，执行适配继续负责时间采样准入、MMIO 解码、IRQ3 路由与 RF/RIP 提交。

本轮保留受限模型的寄存器语义：10 MHz、32 位可见计数器、三个比较寄存器，以及可选 timer 0/GSI3。没有宣称完整 HPET；已有固定配置/忽略写入、其他 timer 能力和 IRQ 副作用提交仍需后续审查。poll 推进 comparator 后产生的边沿必须交付或停止执行，不能把再次 poll 当作失败重试。

验证：以迁移前生产实现为基线，两种配置各执行 50000 次访问，对照结果、返回数据、计数器、comparator 和 IRQ 状态一致。新增常驻测试覆盖显式能力、双实例时钟隔离、enable/disable、32 位回绕、周期合并、重复 poll 无重复边沿、边界及时间倒退拒绝。原 timer100m、安装、优先级测试通过；M2 默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 均构建成功。未执行硬件 Guest 验证。

## HPET IRQ 交付失败保留

`hpet_poll_deliver` 将 comparator 轮询与外部 pulse 交付纳入显式 guard。VM 持有独立的 hpet_delivery，记录 busy、failed 和 pending。轮询仍按原行为推进 comparator；仅外部路由全部成功且未发生重入，才清除 pending。部分路由失败或重入后保留 pending 并锁存 failed，后续调用不能再次轮询或重发边沿。不存在对已发生 IRQ 副作用的回滚或自动恢复承诺。

运行路径仍按 IRQ3 assert、deassert、PIC pulse 的顺序执行。失败状态纳入停止快照，只有完整释放后的 fresh-domain 初始化才清零；原始 hpet_poll 仍是纯模型底层入口，生产交付通过 guard。RIP/寄存器写回失败与其他设备访问的统一事务机制尚未完成。

新增测试提取生产 pulse 函数，逐一注入三个路由步骤失败、三个位置的重入，验证后续轮询不重发；还覆盖双设备失败隔离、空回调、时间倒退及无到期边沿。HPET 模型、timer100m、event_commit 测试和默认/Windows 并行 nested/runtime 并行 nested 三种 M2 构建通过。真实 Guest IRQ 交付尚未验证。

## HPET MMIO 指令提交与设备状态发布

`hpet_access_commit` 在设备副本上执行寄存器访问，只有指令提交回调成功且未发生重入才发布设备状态。VM 持有独立 access guard，纳入停止快照并仅在 fresh-domain 中清零。运行适配拒绝在提交中再次访问或轮询该设备。

原生 BSP/AP 路径先处理 RSP、RF 和 RIP，最后发布普通 GPR；nested 路径还清理 blocking 并完成重入事件处理。失败时设备副本不发布、普通 GPR 不改写，guard 锁存失败并禁止重复执行。已经成功的部分 VMCS 写入以及访问前的时间/IRQ 推进不会回滚，因此该机制要求调用者停止失败路径，不能据此恢复 Guest。

`hv/tests/hpet_commit.sh` 提取实际原生/nested 提交函数与寄存器写回函数，覆盖读写、RSP/普通 GPR、RF、每一步 VMCS 写失败和重入，以及无效访问不调用提交回调、不同设备 guard 隔离。检查使用 UBSan，已加入完整宿主契约入口。基础 CMake 和默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种 M2 构建均通过。测试中的 VMCS 操作为模拟回调，不构成真实 VM-entry 或 Guest 启动证据。

HPET 模型、IRQ 交付及 MMIO 提交接入后，完整 `krnl/tests/linux_host_contracts.sh` 退出码为 0，日志位于 `/tmp/syle-hv-hpet-commit-contracts.log`。随后补充的无效访问与双设备 guard 隔离用例单独重跑通过。

## VMX 初始化的共享硬件步骤

固件与直接内核启动改为共同调用 `vmx_cpu_enable`、`vmx_vmcs_select` 和 `vmx_vmcs_program_guest`。前两个步骤显式接收 CPU/VMCS 资源与操作表，分别执行 VMXON、VMCLEAR/VMPTRLD；后一个提交已准备的 Guest 字段计划，宿主返回状态继续独立提交。声明位于 `arch/x86/vmx/host_state.h`，实现暂留公共链接单元 `linux_vcpu_host.c`。

这些内部步骤不分配或释放页面、不装载 Guest、不负责清理，也不设置 ready。启用失败保持 CPU inactive；选择失败保留 active CPU 和 VMCS 页面，由生命周期调用者决定后续清理。禁止重复 VMXON、在 inactive CPU 上选择 VMCS，以及通过此入口重新绑定 detached VMCS。原 open 入口、阶段诊断和失败清理顺序保持一致。

两套初始化各 128 个故障点、独立硬件步骤的失败保留和准入检查、host 别名隔离、Guest session 和 active VMCS 集合测试通过。最终代码在默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种 M2 配置构建成功。没有重新运行完整宿主套件或真实 VM-entry。

这一步消除两种装载路径重复的硬件操作，为生命周期分离提供共用步骤；`lvh_context` 仍组合能力、宿主状态和 Guest 计划，open 仍统一分配 VMXON/VMCS 页。保留 CPU 后创建新的 VMCS 还需拆分页面所有权验证、初始化与绑定接口，当前不能据此宣称支持 VMCS 复用或多 VM。

## 控制页格式初始化与所有权检查分离

两条装载路径使用共用 `vmx_region_initialize(page, basic, physical_bits, memory)`，完成 VMX 地址限制检查、WB、映射、清零和 revision 写入。接口只接收控制页与硬件/内存服务参数，不接收 Guest 装载结构，也不分配或释放资源。调用者必须先证明页面独占且未激活；它不能替代所有权验证。

Guest RAM/EPT 和 VMXON/VMCS 重复页面检查仍在各自装载适配中，并在调用初始化之前执行，保持发现别名后 quarantine 且不映射、不清零、不释放的约束。新增直接测试验证物理地址上限、VMX_BASIC 的 32 位限制、非法位宽无副作用拒绝、WB/空映射/错位映射失败保留原内容，以及成功时的 revision 与全页清零。

两套各 128 个初始化故障点、直接控制页测试、别名隔离与 Guest session 测试通过；默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种 M2 构建通过。本轮未重跑完整宿主套件或真实 VM-entry。CPU 与 VMCS 页的分配仍由旧 open 入口组织，独立生命周期尚待完成。

## 保留 VMXON 后重建主 VMCS

新增 `lvh_rebind_vmcs`（包括按页面角色分配的入口）及 `fwh_rebind_vmcs`。调用必须位于原固定 CPU、保持 owner 回调有效且不可变，旧主 VMCS 已成功释放、执行已排空。接口重新捕获宿主返回状态、准备 Guest 计划并仅分配 VMCS 页，完成选择与字段写入后设置 ready，不重复 VMXON。

失败不执行 VMXOFF、不自动释放页面。页面初始化完成之前保持 detached，保证初始化失败后不会对未初始化页面执行 VMCLEAR；开始硬件选择后清除 detached，失败需经过 VMCLEAR/INVEPT 后才可释放。新 Guest 内存与保留的 VMXON 页发生别名时进入 quarantine，不再清理或分配。该接口不证明其他 VMCS、远程执行、DMA 或 Guest 内存已排空，调用者仍须履行原有生命周期约束。

固件和直接内核两套模型各覆盖 111 个重建故障点，逐项验证 CPU 保持 active、控制页所有权保留、显式清理后可再次绑定。另覆盖角色分配、空角色回调拒绝、重复绑定拒绝、保留 VMXON 页与新 Guest 内存别名隔离。原两套各 128 个 open 故障点、host 别名与 Guest session 测试通过。默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种 M2 构建通过。

正式管理后端尚未改为保留 CPU 池并调用新接口；当前是完成底层重建能力及验证，不等于 VM/vCPU/CPU 生命周期已全面分离。本轮未重跑完整宿主套件，也未验证真实 VM-entry。

## 宿主控制寄存器恢复状态归入 CPU 会话

`firmware_cpu_session.control` 统一持有宿主 CR0/CR3/CR4 和 BSP 的 VMXE 修改标记。正式运行器及历史 quiet 入口不再使用独立的 saved_cr 全局变量；物理 AP 保存的 CR4 从任务邮箱对象迁入所属 CPU 会话。现阶段 BSP 使用完整 guard，AP 仍按原逻辑仅使用 CR4，没有改动硬件指令或恢复条件。

四个迁移文件逆向替换字段路径并忽略删除的旧声明后，与迁移前文本完全一致。默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 构建通过。

正式后端的 CPU 保留接入仍须同时处理三个边界：`fmg_fresh_domain` 目前会清零 CPU 会话；`fmg_release` 以关闭所有 CPU、恢复 CR4 和分配页数回到 VM 创建前基线为成功条件；`hv_instance_disable` 目前只调用 VM 的 REAP，没有独立 CPU 池关闭步骤。后续必须为实例建立 CPU 资源关闭职责，并分别记录 VM 和 CPU 资源基线，才能在 VM 销毁后保留 CPU。不能只将 fwh_open 替换为 rebind，也不能仅跳过 lvh_close。

上述共享 VMX 初始化、控制页初始化、VMCS 重建及 CPU 恢复状态迁移后，完整宿主契约套件退出码为 0，日志 `/tmp/syle-hv-cpu-lifecycle-contracts.log`。这覆盖当前宿主模型与构建约束，不提供真实 VM-entry 证据。

## 实例资源与 VM 生命周期分离接口

新增 `hv_instance_resources` 与 `hv_instance_init_resources`，让实例独立持有资源回调、上下文和所有权标记。enable 仅在首次启用时获取资源，调用前记录所有权，因而获取失败也必须通过 disable/release 清理。VM 的 DESTROY/REAP 不触发实例资源关闭；实例 disable 先完成 VM REAP，再释放实例资源。任一步失败均保留 draining，阻止启用和创建 VM；资源关闭失败后的重试不重复已经完成的 VM 回收。

回调必须在错误返回时也恢复安全宿主上下文，资源释放支持部分清理后的重试。transitioning 防止获取与释放回调重入管理操作。旧 init 不安装回调，保留现有正式后端行为；正式 CPU 池注册、独立基线和 fresh-domain 调整仍未接入。

实例测试覆盖 VM 销毁后资源保留、再次创建不重复获取、VM stop/release 失败阻止实例关闭、实例关闭失败重试、部分获取失败且无 VM 时清理、回调重入、代数保留和重新初始化。该测试已加入完整宿主契约入口。本轮实例、固件安装和控制台上下文测试，以及基础 CMake 和三种 M2 配置构建通过；未重跑完整套件或真实 VM-entry。

## 管理注册与资源获取分离

新增内部 `hv_management_register`，将后端注册和实例资源获取分成两个动作。注册不调用资源回调、不允许创建 VM；`hv_enable` 才获取资源。获取失败时保留 management 实例及其回调，停用和退出仍可触达清理路径，不能用重新注册覆盖它。原 `hv_management_bind` 通过同一注册入口实现无独立资源回调的兼容流程。

新增独立进程测试直接调用真实全局管理入口，验证延后获取、部分获取失败、重复启用拒绝、关闭失败后的重试、VM 销毁后资源保留、退出失败不撤销身份，以及最终退出后的永久撤销。测试纳入 instance.sh，因此随完整契约入口执行。实例及管理测试、固件安装与控制台测试通过；基础 CMake 及默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。正式 CPU 池回调仍待接入，本轮未重跑完整宿主套件或真实 VM-entry。

## 物理 AP 池的状态归属

新增 `core/firmware_host_pool.h`，保存原 fmp_operation 与 fmp_cpu 定义，并用 `firmware_host_pool` 持有 AP 邮箱数组、宿主 APIC、CPU 数量、BSP 身份、执行选择、跨 CPU 计数和批量写入阶段标记。六个运行/管理/nested 适配文件改为通过 host_pool 显式访问，不再各用独立全局变量。

原邮箱结构字段及其 64 字节对齐保持不变，pool 使用静态零初始化存储，保证内核 AP 回调持有的地址稳定。VM 的 vCPU 状态、VMCS 与设备仍在原 VM 对象；BSP CPU 会话仍单独持有，实例级统一池生命周期尚待接入。新头文件沿用运行适配器的 SYLE_M2_RUNTIME_PARALLEL 配置，必须在相同配置下使用。

六个文件逆向恢复字段路径并去掉迁移的声明后，与原实现逐字一致。默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种构建，以及调度优先级、实例/管理资源、安装与 nested LAPIC 测试通过。没有改变任务发布/完成顺序、IPI 行为或启用 CPU 复用；未重跑完整宿主套件或真实 VM-entry。

## BSP 会话并入统一宿主池

宿主池增加 BSP 会话，正式运行器与历史 quiet 入口均通过 `host_pool.bsp` 引用。单 CPU 构建仅保留 BSP 成员，多 CPU 构建增加原 AP 任务邮箱、拓扑与协调状态。运行器不再单独声明 bsp_session。新头文件以 SYLE_M2_RUNTIME_SMP/HOST_PARALLEL 决定并行字段，不依赖派生宏 SYLE_M2_RUNTIME_PARALLEL 的定义顺序。

15 个修改文件逆向恢复字段路径和声明位置后与原实现逐字一致；默认、Windows、runtime 配置下编译检查确认头文件引入顺序不改变大小和对齐，AP 邮箱仍按 64 字节对齐。三种 M2 构建，以及实例/管理、安装、调度优先级、HPET 提交和 nested LAPIC 测试通过。

本轮统一存储归属，不改变资源释放条件。fresh-domain 仍按原流程清零已关闭的 BSP 会话；正式实例资源回调、VM/CPU 分开计数和 CPU 复用仍未接入。未重跑完整宿主套件或真实 VM-entry。

## AP 主 VMCS 释放与 CPU 关闭分步

AP mailbox 新增 FMP_RELEASE_VMCS，对应 `fmp_release_primary`。仅已绑定的物理 owner 且仍在 VMX operation 时可调用；它执行现有 lvh_release_vmcs，不执行 VMXOFF、不恢复 CR4、不清除 native backend。调用方仍须先 join 所有执行并清除该 AP 其他 Guest/nested VMCS，不能把主 VMCS 释放当作整个 CPU 的排空证明。

FMP_CLOSE 复用同一主 VMCS 释放步骤，随后维持原有 CPU 关闭与 CR4 恢复流程。正式 VM 释放仍使用 CLOSE，尚未改为保留 CPU；独立释放命令提供后续池调度所需的物理 owner 入口。Guest 页面分配器本身不依赖 VMXOFF，能否释放取决于调用层的 VMCS 清除、EPT 失效及设备排空凭据。

两套各 128 个初始化和 111 个 VMCS 重建故障点、active VMCS 集合测试以及三种 M2 构建通过。独立 AP 命令尚无真实硬件执行证据。CPU 复用是一项可选运行策略，职责分离不应要求默认长期保留 VMXON；当前继续采用销毁 VM 时关闭 CPU 的策略。

## 共享 VMX 控制实现迁入架构目录

`arch/x86/vmx/host.c` 接管能力探测、宿主状态捕获/写入、VMXON/VMCS 选择、控制页初始化、Guest 字段计划提交，以及 detach/release/quiesce/close。共享函数体逐字迁移；`linux_vcpu_host.c` 缩减为 69 行，保留 Linux Guest 内存别名验证、分配和 open/rebind 装配。固件路径也链接同一架构实现。类型和部分 API 的历史 linux/lvh 命名尚待统一。

更新两处 M2 源集、八个直接编译脚本及三个历史 Make 目标的架构对象依赖。历史 Make 完整镜像未重建。扩展检查发现四个旧测试仍使用此前资源拆分前的字段，已同步为 cpu.active/cpu.page/vmcs.page；异常上下文测试允许通过 EFI_PREFIX 指定已有依赖。

两套初始化/重建、别名隔离、VMX 关闭屏障、控制页角色分配、会话关闭屏障和异常上下文测试通过，三种 M2 构建通过。session_full_pinned 测试依赖 `/workspace/shared/clock-evidence/inputs/manifest.json` 及对应镜像，当前未找到这些输入；已单独验证编译成功，但没有运行该测试，也未用其他输入替代其固定证据集。真实 VM-entry 尚未验证。

完整 `krnl/tests/linux_host_contracts.sh` 退出码为 0，日志 `/tmp/syle-hv-vmx-arch-contracts.log`。该入口没有包含上述缺少镜像的 session_full_pinned，完整套件通过不消除它的验证缺口。

## VMX 类型与装载头文件隔离

能力、字段和计划容器迁入 `arch/x86/vmx/field_plan.h`；宿主状态、回调、上下文及通用关闭接口迁入 `arch/x86/vmx/host.h`。`memory/ops.h` 独立声明原 sg_memory_ops，simple_guest.h 通过包含它保持兼容。结构字段、顺序和函数签名不变，历史 lvp/lvh/sg 前缀暂时保留。

架构实现与 native backend 只包含硬件层类型，固件计划/VMCS 适配只依赖共享架构接口和自己的装载接口。Linux Guest 会话显式包含 linux_vcpu_host.h，替代此前从 native backend 获得的隐式装载依赖。Linux 特有异常配置宏仍留在 linux_vcpu_prepare.h。

新增 vmx_headers.sh 并接入宿主契约套件：检查 VMX/native backend 不导入 Linux 或原型 Guest 装载接口，固件 VMCS 适配不导入 Linux 接口；同时设置相互冲突的 Linux PF profile，确认硬件层不依赖这些装载宏。独立隔离检查、两套初始化/重建、关闭屏障和页面角色测试通过。

修复 Linux 会话的隐式依赖后，完整宿主套件退出码为 0，日志 `/tmp/syle-hv-vmx-types-contracts-2.log`；基础构建及最终默认/Windows 并行 nested/runtime 并行 nested 三种 M2 构建通过。真实 VM-entry 与缺少固定输入的 session_full_pinned 仍未验证。

## Guest 内存模块不再引入原型 Guest 接口

firmware_memory.h 与 linux_guest_memory.h 改为直接包含 memory/ops.h，移除只为获取 sg_memory_ops 而包含的 simple_guest.h。固件内存显式包含 stddef.h 提供 size_t，不再借用原型镜像/启动接口的传递包含。内存结构、分配和 EPT 算法没有变化。

vmx_headers.sh 扩展到默认、Windows 和 runtime 配置：固件 VMCS/内存不能引入 Linux 或原型 Guest 装载接口，Linux Guest 内存也不能引入原型 Guest 接口。三配置隔离检查、固件/Windows 内存回收及别名隔离、Linux 内存故障边界、native/nested MMIO 页表验证、两套 host 初始化/重建、安装和控制台测试通过。基础构建与三种 M2 构建通过。本轮未重跑完整宿主套件或真实 VM-entry。

## MMIO MOV 宽度由设备决定

原共用 firmware_device_mov 在 Windows 配置接受 32/64 位，而其他配置只接受 32 位。原生 BSP/AP 的 LAPIC 调用路径随后将 store_value 转成 uint32_t，没有另行拒绝 64 位访问；IOAPIC 的宽度拒绝也位于可能提交页表 A/D 更新的验证之后。

现由调用方显式提供设备最大宽度：LAPIC/IOAPIC 当前模型只接受 32 位，HPET 接受其模型已有的 32/64 位访问。共用路径先检查支持的宽度与自然对齐，再进入内存验证。默认配置的 HPET 也可执行 64 位访问；不支持的 LAPIC 宽度不再被截断后执行。此处描述的是现有设备模型的准入范围，不宣称完整设备指令语义。

新增 device_mov.sh 提取实际适配函数并链接真实 MOV 解码器，在默认和 Windows 配置覆盖 8/16/32/64 位读写、设备宽度限制、未对齐访问、内存证据失败和 GPR 不变性。测试确认宽度拒绝发生在内存验证前，并加入完整宿主契约入口。另补充真实 walker 的 64 位窗口验证；MMIO、HPET 模型/提交/IRQ 交付测试及三种 M2 构建通过。

页表 A/D 更新仍区分配置，nested 路径已有单独的 LAPIC/IOAPIC 32 位限制，本轮未统一整个 MMIO 状态机。未重跑完整宿主套件或真实 Guest 启动。

## 设备访问共用页表 A/D 提交机制

将已有 fmm_device_access 与 commit_walk 从 Windows 专属区域移到公共实现，原生设备 MOV 路径直接调用同一接口，不再按 Guest 配置选择“纯验证”或“补齐 A/D”。commit_walk 接收可选页表槽地址翻译回调，普通路径为空，nested 路径传入原 nested_ram，因此保留 L2 页表映射与写权限检查。

新流程仍先验证完整退出证据、页表权限和所有需要写回的目标，再 OR 入 A/D 位。要求 Guest 执行、页表及所有权在检查到提交期间保持冻结。fmm_validate 仍为无副作用的严格验证接口，没有改成自动更新。Guest CPU 模式、物理地址宽度、NX 等其他配置分支不在本轮范围。

默认配置新增四级页表缺失 A/D 的读写用例，以及四次读取映射和四次提交映射各自失败时全表保持不变的检查；GPA 不匹配也不允许部分提交。现有 Windows/nested MMIO、设备 MOV 宽度测试通过，三种 M2 构建通过。未提供真实 Guest 执行证据。

上一轮 MMIO A/D 统一后的完整宿主契约套件已确认退出码为 0，日志为 `/tmp/syle-hv-mmio-ad-contracts.log`；该结果不包含真实 VM-entry。

## HLT/PAUSE 状态归入 vCPU

`firmware_vcpu_execution` 现在持有 HLT、PAUSE 的退休/失败凭据，以及 HLT 唤醒 EOI 计数。正式运行器、管理快照与 fresh-domain 初始化、磁盘访问门禁和性能观察统一访问 BSP vCPU 成员；历史 quiet 适配同步更新。原事务接口要求状态对应单个 VMCS 生命周期，运行文件不再单独持有这些全局状态。宿主 HLT 能力标志仍在原能力检测路径，不混入 Guest 状态。

七个适配文件去掉原声明并逆向恢复字段访问后，与修改前逐字一致；没有改变 HLT/PAUSE 的准入、指令退休、失败停止或 IRQ 唤醒算法。状态只在原先完成 VMCS/内存释放后的 fresh-domain 流程清零，AP 尚未改用这一套 BSP HLT 事务实现。

HLT 三配置、PAUSE 默认/Windows、安装三配置、VMX 头文件隔离和实例/管理生命周期测试通过；默认、Windows 四 vCPU＋宿主并行＋nested、runtime 四 vCPU＋宿主并行＋nested 三种 M2 构建通过。本轮未重跑完整宿主套件，也未执行真实 Guest。正式入口的实例资源回调装配和其他全局状态仍需继续收拢。

## 定时器 IRQ 会话与窗口归入 vCPU

`firmware_vcpu_execution` 持有 irq_session、irq_route 和 irq_window。它们分别跟踪 VMCS 绑定的 IRQ 投递凭据、旧定时器向唯一 owner 的交接，以及 VMCS 中断窗口控制。正式运行器、BSP APIC 访问适配、Windows IRQ 交接、HLT、磁盘门禁和管理快照/清理均改为访问 BSP vCPU；历史 quiet 适配同步更新。独立的旧 IRQ 实验入口没有引用这些共享适配，保留其自身实验状态。

irq_route.owner 绑定同一 vCPU 中的 irq_session.owner；source 仍绑定现有 active_apic 时钟。对象必须保持地址稳定，原有交接、隔离和销毁后初始化顺序保持不变。八个适配文件逆向恢复字段访问并移除原声明后，与修改前逐字一致。此轮明确存储归属，尚未移除 active_apic 全局对象或统一 AP 与 BSP 的全部 IRQ 实现。

IRQ 组合、会话交接、路由、投递、中断窗口、HLT 三配置、安装三配置及头文件隔离测试通过，默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。本轮未重跑完整宿主契约套件，也未验证真实 VM-entry。

## 固件 APIC 与定时器来源归入 vCPU

原运行器全局 active_apic 迁入 `firmware_vcpu_execution.firmware_apic`。它包含固件阶段的 APIC、定时器和时钟参考，交接后仍为 IRQ 路由保存来源；运行期 lapic 继续独立保存可编程状态，不能在进入 Guest 前从旧来源覆盖它。irq_route.source 与 irq_route.owner 现在指向同一稳定 vCPU 对象中的来源和目标，原有生命周期与唯一 owner 约束不变。

正式运行、nested/并行适配、设备/PS2、诊断与管理路径共 13 个文件仅更换存储路径，去除原声明并逆向替换后与修改前逐字一致。历史 quiet 路径同步迁移，独立旧 APIC/clock/IRQ 实验保持原样。runtime_priority 测试改用真实 vCPU 中的旧来源，并在新的测试域显式设置与运行 LAPIC 不同的 TPR，继续验证不会从旧来源覆盖运行态。

运行期优先级/NMI、安装三配置、头文件隔离、IRQ 会话交接、APIC 时钟事务、IRQ APIC 及 HPET 提交测试通过，默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。本轮未重跑完整宿主套件，未执行真实 Guest；正式实例生命周期装配和其他共享状态仍待整理。

## 正式固件入口分离注册与启用

firmware_managed_install 改用 hv_management_register，成功后只完成后端注册与 VM 固定初值设置，实例仍为 DISABLED。内核启动装配在安装返回后显式调用公开 hv_enable，成功后才进入 Ring3 管理程序。由此不会在 VM 初值设置前开放管理操作；以后延后启用可沿用相同接口。默认启动仍立即启用，没有改变 CREATE 时获取 CPU/内存、销毁 VM 时关闭 CPU 的现行策略，也没有安装虚构的空资源回调。

更新安装契约，并在原三配置安装测试内加入真实 instance.c/guest_control.c 的集成测试：运行提取出的正式安装函数，验证注册不调用后端、未启用拒绝 CREATE、显式和重复启用、disable 回收并关闭准入、重新启用产生新 handle，以及最终退出后拒绝重新注册/启用。后端硬件操作使用测试回调，因此这些是管理边界证据，不是 VMX 执行证据。

三配置安装/注册集成测试和实例资源生命周期测试通过，基础 CMake 重新配置构建及默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。此前临时基础构建目录已不存在，本轮使用 `/tmp/syle-hv-register-base` 重建；没有沿用缺失目录的旧结果。正式 CPU 池与实例资源回调的接合、其他全局状态、完整退出语义仍待推进；本轮未重跑完整宿主套件或真实 Guest。

## VM 级虚拟时间状态

全局 virtual_tsc 迁入 `firmware_vm.tsc`。BSP、AP 和 nested 路径沿用同一时间起点，管理快照与 fresh-domain 清理使用对应 VM 成员。该旧适配结构还保存 BSP 的采样、调整与失败凭据，AP 调整量仍由 AP 持有；本轮没有将混合职责误描述为完整的多 vCPU 时钟模型，也没有改变频率、偏移或时间单调性检查。

五个适配文件逆向恢复字段路径、移除原声明后，与修改前逐字一致。TSC 读写测试、三配置安装/真实管理注册集成测试、头文件隔离检查通过，默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。真实 VM-entry 仍未验证。

本轮随后执行完整 `krnl/tests/linux_host_contracts.sh`，退出码为 0，日志 `/tmp/syle-hv-owners-contracts.log`。覆盖最近的 HLT/IRQ/APIC/TSC 状态迁移和正式注册/启用拆分；仍不包含真实 Guest 启动与缺少固定镜像输入的 session_full_pinned 验证。

## AP 使用公共 vCPU PAUSE 状态

移除 firmware_ap_cpu 中重复的 fpa_state，AP 保护模式 PAUSE 路径改用 execution.pause，与 BSP 的状态归属一致。pause_until 等调度等待字段仍由 AP 调度状态持有。AP 快照原本覆盖整个 AP 对象，回收在 VMCS 释放后清零整个 AP 对象，因此迁移后的凭据继续参与快照与相同的回收流程；没有增加执行期间的清零。

现有实模式 PAUSE 适配仍独立，其退休/失败处理需在后续退出语义统一中处理。本轮不改变它，也不将 AP 的 HLT 调度状态与 BSP HLT 事务状态强行合并。PAUSE 默认/Windows、三配置安装/注册、运行优先级测试通过，Windows 和 runtime 四 vCPU＋宿主并行＋nested 构建通过；未重跑默认构建、完整套件或真实 Guest。

## PAUSE 共用退休提交

从 fpa_handle 提取 fpa_commit，按原顺序清除 RF、清除 STI/MOV-SS 阻塞、写入下一 RIP，最后发布 completed。保护模式原路径和 AP 实模式适配共用此提交函数。模式、字节、VMCS 身份及 next-IP 验证仍由调用方负责，提交函数保留独占、flags/阻塞条件、计数溢出、重入和永久失败检查。

实模式此前直接串联 VMWRITE，部分写入失败仅返回 false；现在同样将 execution.pause 标记为失败，拒绝后续提交，且只在全部成功后记录完成。没有增加自动回滚或失败重试，也没有扩大实模式指令的准入范围。删除了原适配中以特定 Guest trampoline 描述通用 PAUSE 的注释。

原默认/Windows PAUSE 测试通过；新增公共提交测试覆盖每个写入点修改后返回失败、失败后拒绝重试、每个写入点回调重入，以及独占/阻塞/溢出拒绝，已接入原测试脚本。Windows 和 runtime 四 vCPU＋宿主并行＋nested 构建通过。本轮未重跑完整宿主套件，未验证真实 Guest 或完整实模式执行序列。

## 实模式 PAUSE 验证从 AP 片段抽出

新增公共 fpa_real_handle，显式接收 vCPU 的 PAUSE 状态、Guest 内存和 VMCS 读写接口。AP 实模式适配只负责传参；原有 segment:offset、flags/阻塞、事件与指令字节检查移入模块，验证后调用同一 fpa_commit。入口先拒绝已失败或计数溢出的状态，避免失败后再次读取 Guest/VMCS。调用者仍需证明实际退出原因、实模式和当前 VMCS 身份；没有将这些外部证据伪装成模块已验证的条件。

新增测试使用真实 firmware_memory 读取 F3 90，默认和 Windows 配置覆盖合法退休、七个 VMCS 读取失败、三个修改后返回失败的写入点、失败后零额外访问，以及无效段/事件、IP 越界、长度、错误指令和隔离内存。原保护模式与公共提交测试也通过。Windows/runtime 四 vCPU＋宿主并行＋nested 构建通过；未重跑完整套件，也未验证真实 Guest 执行。

## PAUSE 的 TSC scaling 控制判断不再按 Guest 配置分支

fpa_handle 原本只在 Windows/runtime 编译配置接纳既有的 scaling＋offset＋原生 RDTSC 控制组合，默认配置即使读到相同 VMCS 控制也拒绝。现统一按实际控制值判断：保留原基础控制和 scaling 组合规则，不再以 Guest profile 宏决定是否执行该规则。其他模式、页表、字节与事件准入保持原样，不宣称支持任意 VMCS 控制组合。

默认测试现无条件枚举 scaling 下 offset/RDTSC-exiting 的四种组合，确认只接纳已有实现支持的 offset 开启且 RDTSC-exiting 关闭组合；Windows 用户态已有对应准入/拒绝测试。PAUSE 默认/Windows、实模式及公共提交测试通过，默认和 runtime 并行 nested 构建通过。本轮未重建 Windows 镜像、未重跑完整套件或真实 Guest。兼容模式取指与 next-IP 的其余配置分支仍待系统统一。

## 代码段与 IP 回绕接口归入 x86 架构层

firmware_windows_cs.h 的两个纯函数迁入 arch/x86/code_segment.h，命名为 x86_flat_user32_cs 与 x86_flat_user_next_ip。谓词和数值转换保持不变，PAUSE、TSC、内存验证、磁盘与运行器调用更新，删除旧头文件。接口明确只识别当前支持的平坦 DPL3 32 位代码段描述符，不能单凭该谓词证明 IA-32e 兼容模式、CS.base/limit 或访问权限；调用者仍负责完整准入。

PAUSE/TSC 无条件引入架构头文件，但模式准入与 next-IP 调用处原有配置条件尚未扩大。PAUSE、TSC、native/nested MMIO 与 Windows NX/high-PCI 测试通过；接口迁移后的默认/Windows 并行 nested 构建通过。最后移除两处头文件包含条件后重新执行 PAUSE/TSC 测试通过。本轮未重跑完整套件或真实 Guest。

## 分页模式验证与配置装配分离

新增 arch/x86/paging_mode.h，用显式 x86_paging_mode_policy 描述允许的 CR4、物理页掩码、CR0/EFER 可选位和代码段范围。架构验证函数不包含 Windows/Linux/M2 宏，也不依赖 Guest 内存对象。MMIO 适配层继续验证 prepared/quarantined/map 所有权条件，再将现有构建选项转换成策略并调用架构函数。

本轮保持原策略：严格内核 64 位、平坦 64 位、平坦 64 位＋用户 32 位三种代码段范围，连同原 cache-state、SCE/NXE 和物理地址掩码约束不变。策略只能由可信宿主按已实现能力构造，不能接受 Guest 提供的放行掩码。编译配置仍在适配层存在，运行时能力配置、页表 walker 的其余分支尚未统一。

native/nested MMIO、NX/high-PCI、PAUSE 默认/Windows/实模式和 TSC 测试通过；默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。本轮未重跑完整宿主套件或真实 Guest。

## 页表地址域翻译不再绑定 Windows 配置

fmm_memory 的可选 nested_ram 回调现在属于公共接口，页表读取与指令取址统一按回调是否存在决定是否先翻译 L2 地址。fmm_nested_device_access 移出 Windows 编译分支，保留其页表写权限检查及全部目标预验证后提交 A/D 的规则。没有回调的原生路径保持原地址处理。

原生 fmm_device_access 显式拒绝携带 nested 回调的请求，防止“读取时通过翻译、提交时却按原生地址写回”混用地址域；nested 入口增加 NULL 拒绝。调用方应选用对应接口。默认配置现在也执行原先只在 Windows 配置运行的非恒等 L2→L1 页表映射、执行权限、退出证据及逐级写入授权测试，另检查地址域混用和 NULL 拒绝。

native/nested MMIO、默认/Windows PAUSE、设备 MOV、头文件隔离和 TSC 测试通过；默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。NX、物理地址范围及其他模式能力仍由既有配置装配，本轮没有宣称整个 nested 运行路径已解除 Guest 配置约束。未重跑完整宿主套件或真实 Guest。

## 页表权限遍历共用实现

walk 中移除用户页权限、NX 累积与平坦用户 32 位地址范围检查的配置条件，所有模式使用同一计算过程；是否允许对应模式/EFER 位仍由入口策略决定。默认模式不接纳用户 32 位或 NXE，因此这一合并不扩大默认模式支持范围。设备退出属性统一按 RW/U/S/NX 的遍历结果比对，默认配置仍拒绝与结果不符的 NX 属性位。

页表 walk 函数体已无 Guest 配置条件，地址掩码和保留位集合仍由适配层编译策略提供。native/nested MMIO、默认 NX 元数据拒绝、Windows NX/high-PCI、PAUSE 默认/Windows/实模式和 TSC 测试通过，三种 M2 构建通过。完整套件及真实 Guest 本轮未执行。

## 显式分页策略接入遍历与诊断

fmm_memory 增加可选的只读 fmm_paging_policy，包含架构模式策略和页表项保留位掩码。策略必须由可信宿主提供，在整个操作中保持有效且不变；NULL 继续选择现有构建配置作为迁移默认值。mode、walk 和只读诊断统一选择该策略，不再各自固定物理页掩码。诊断的原高 32 位一概拒绝也改为依据同一保留位/NXE 规则，以免其报告与真实翻译相矛盾。

同一测试二进制中显式声明 36 位物理地址与 NX 能力，验证高地址叶子数据读取、NX 取指拒绝、诊断到达同一叶子，以及收窄地址范围/撤销 NX 能力后的拒绝；默认和 Windows 配置均执行这些用例。native/nested MMIO、PAUSE 和 TSC 测试通过，默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。

正式调用方尚未由 VM 统一装配并传递该策略，仍使用兼容默认值；这一步是后续移除构建配置默认分支所需的实际调用接口，不宣称已完成 VM 能力管理。完整宿主套件与真实 Guest 本轮未执行。

## 正式 VM 持有并绑定分页策略

firmware_vm 增加普通/启动两份分页策略，正式 prepare_firmware_memory 仅在内存准备成功后，用现有 profile 构造并绑定到 firmware_memory。所有以该内存对象创建的 fmm_memory 默认继承 VM 策略，ap_startup_cache_state 选择启动策略；事务级显式策略仍具有最高优先级。两份 VM 策略加入管理快照。当前 profile 构造仍依据构建配置，后续可用真正的 VM 能力配置替换该构造过程。

内存模块仅保存不透明策略指针，不导入架构验证实现。fresh 检查拒绝残留绑定；部分释放保留指针，完全释放才清除，策略本体随稳定 VM 对象持有。测试覆盖普通/启动继承、事务覆盖，以及释放失败保留绑定和重试成功清除。原始 MMIO、内存回滚/Windows 内存类型、PAUSE、TSC、安装和头文件隔离测试通过。

正式路径不再需要每次访问重新选择构建默认策略；未迁移实验及独立测试的 NULL 回退暂时保留。默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。完整套件及真实 Guest 本轮未执行。

## 宿主套件覆盖审计与当前架构说明同步

检查 linux_host_contracts.sh 的实际调用列表发现：它此前没有运行 firmware_memory、firmware_mmio_memory、firmware_pause、firmware_tsc_read 四组脚本。前述各轮对这些行为的证据来自单独执行的测试，不能把旧“完整宿主套件通过”理解为自动覆盖这些固件路径。本轮将四组明确接入统一入口，并更新 hv/README.md 的状态归属、正式注册/启用、分页策略和 PAUSE 提交说明。

重新核对正式运行器及共享片段，仍直接引用 kernel_debugger.h、host_clock_cpuid_diag.h 和 virtio_blk 的 RAM 适配、持久化传输、ATA/xHCI 头文件。调试寄存器、页表/ROM 访问事务、宿主时钟来源及观察记录仍有全局存储。这些是后续宿主边界和状态归属的具体剩余项，不能因近期分页逻辑抽取而认定 HV 已独立。

新增四组固件测试后的完整入口已重新运行，退出码为 0，日志 `/tmp/syle-hv-paging-integration-final.log`。四组也单独执行通过，日志 `/tmp/syle-hv-firmware-integration.log`。首次旧运行因运行中编辑脚本导致 shell 读取位置错位，以 127 退出，其结果作废；以上最终运行在固定脚本上执行。本轮无产品代码修改，验证范围仍是宿主模型和编译检查，不包含真实 Guest 或缺少固定镜像的 session_full_pinned。

## 时钟 CPUID 诊断归回 HV

host_clock_cpuid_diag 的所有当前使用者都在 HV，函数仅采样 CPUID 并输出诊断，不依赖内核私有状态。实现从 krnl/host_clock_cpuid_diag.h 迁至 hv/diagnostics/clock_cpuid.h，使用公开 host_log.h，不再手写日志 extern；读取叶子、输出内容与调用时机不变，明确它不能代替时钟能力准入。

正式运行器、五个旧观察入口及 quiet 实验改用新路径；三份历史 M2 源码覆盖中的引用按其装配到 krnl 的位置同步更新。删除旧内核头文件，保持单一实现。默认、Windows 并行 nested、runtime 并行 nested 构建及 VMX 头文件隔离检查通过。历史实验完整镜像未重建，完整套件与真实 Guest 本轮未执行。正式运行器仍直接引用 kernel_debugger.h，存储适配依赖也未在此轮处理。

## 宿主调试边界与 Guest 读取回调

新增公开 host_debug.h，提供同步暂停、PF 调试触发条件和 nested 调试选择，不包含内核 frame、异常处理或栈注册声明。正式运行器改为包含该公共接口。内核 kernel_debug_stop 保留为启动阶段的包装；HV 使用 host_debug_stop 并显式传入检查与 Guest 读取回调。

删除内核对 HV 全局 kernel_debug_read_guest_entry 符号的反向调用，Guest 读取实现改为 HV 内部静态函数。内核只在同步暂停期间借用回调，返回即清除；普通内核暂停或故障无 Guest 回调时，页表检查命令报告不可读取。调用方必须保持内存和 VMCS 上下文稳定，接口不支持重入暂停或并行 Guest 执行。

新增 host_debug 测试提取真实 stop 函数，用模拟 break 检查暂停期间可访问、普通内核暂停隔离以及返回后回调撤销，已加入统一宿主入口。默认、Windows 并行 nested、runtime 并行 nested 三种启用 kernel-debug 的构建通过；初次 nested 构建发现前置声明缺失，补齐后两种 nested 构建重跑通过。未执行真实串口调试会话或重跑完整套件。HV 共享设备片段中的存储私有依赖仍待拆分。

## 块存储契约与 Guest virtqueue 类型分离

从 krnl/devices/virtio_blk/rw_backend.h 抽出 vrw_store、vrw_batch 及现有批量容量定义，置于公开 include/syle/host_block.h。字段、顺序、宏值和读写/flush 的成功失败契约不变；虚拟设备 backend 通过包含公共接口使用它。ATA/xHCI 头文件直接包含 host_block，不再导入 Guest virtqueue/backend 类型，物理驱动实现保持不变。

新增默认/Windows 头文件隔离检查，拒绝物理存储接口传递导入 Guest 模型，已加入统一宿主入口。virtio RW 队列、PIO/DMA、USB 写窗口及 xHCI 失败排空测试通过，三种 M2 构建通过。批量容量仍按现有构建配置选择；设备选择、关闭、虚拟 virtio 模型和 Guest RAM 适配仍需继续拆分。本轮未重跑完整套件或真实存储/Guest 执行。

## 虚拟 virtio 块设备迁入 HV 源集

backend、transport、rw_backend、rw_transport、firmware_ram_adapter 五组 C/头文件从 krnl/virtio_blk 移到 hv/devices/virtio_blk。队列、配置寄存器和 Guest RAM 访问实现保持原样；共享块存储类型使用公开 host_block.h。五个编译单元从 syle_kernel 源集转入 syle_hv 源集，物理 ATA/xHCI 驱动继续归内核。

正式和 quiet 适配、直接测试脚本、历史 persistent Make 规则、L2 实验构建引用已更新。USB write_window 原先通过 rw_backend.h 获取块类型，改为直接包含 host_block；DMA 测试也移除无关 Guest 模型依赖。旧 krnl 虚拟模型路径已无非文档引用，旧文件已移除；tests/virtio_ro 内独立历史原型仍保留，未在本轮合并。

virtio RW、DMA、USB 写窗口、Guest RAM/只读 PCI 设备、头文件隔离及 xHCI 失败排空测试通过，三种 M2 构建通过。firmware_disk 和 virtio_rw 两个脚本加入统一宿主入口；本轮单独执行过，尚未重跑扩展后的完整套件。历史 Make/L2 实验镜像与真实设备/Guest 未执行。

## 虚拟块设备状态归入 VM

firmware_vm_devices 现在持有磁盘 PCI/队列状态和 Guest RAM 适配器。按现有持久化配置显式声明 vrwt 或 vrt，不再通过 include 前的 `#define vrt vrwt` 替换结构类型。I/O 暂存副本使用设备成员的实际类型；函数适配宏暂时保留。正式、quiet、管理快照、abort/回收和性能路径均改用 VM 成员，指向 Guest RAM 的回调上下文仍处于稳定存储中。

八个适配文件逆向还原成员访问及临时副本类型、去除原声明/类型宏后与原操作逐字一致。创建、发布、abort 和销毁后的清零顺序不变；宿主 persistent_store、早期 boot_store 及统计仍在原位置，未宣称所有存储状态已完成对象化。

Guest RAM/只读 PCI、virtio RW/DMA/USB 写窗口、三配置安装/注册和头文件隔离测试通过。初次构建发现临时副本仍依赖已删除的类型宏，改为成员类型后，默认、Windows 并行 nested、runtime 并行 nested 三种构建通过。完整宿主套件、历史 quiet 完整镜像和真实 Guest 本轮未执行。

## 持久化存储绑定归属与显式磁盘装配

persistent_store 和 persistent_uses_xhci 收入 VM.devices.backing，flush、关闭、延迟服务、热重启及性能观察使用同一 VM 绑定。早期 boot_store 仍是启动阶段临时转交对象；原有绑定与驱动选择顺序、热重启保留条件及 fresh-domain 清零条件不变。宿主驱动自身仍保留其物理设备状态。

删除 vrt_init/config/io 的文本替换宏，共享磁盘片段通过明确的 disk_transport_init/config/io 函数调用只读或可写实现；firmware_disk_device 用正式 typedef 描述配置选定的设备类型。持久化初始化仍包含现有容量和存储绑定检查，不用一个通用空包装绕过它。

virtio RW、DMA、USB 写窗口、Guest RAM/只读 PCI、安装与头文件隔离测试通过；三种 M2 构建覆盖可写配置，另直接编译提取出的实际装配函数验证只读分支类型。未重跑完整套件，未重建历史 quiet 镜像或执行真实 Guest。底层驱动选择/关闭仍由 HV 直接调用，下一步需收敛为宿主存储服务。

## 宿主绑定审查发现并修复 xHCI 部分初始化缺口

检查拟抽取的存储绑定服务时发现，syle_xhci_bind 原先把所有数据缓冲页分配放在 `if (!xh.scratch)` 内。scratch 成功、任一数据页失败后，下次绑定会因 scratch 非空而跳过全部数据页准备，可能将空 data_va/data_pa 带入控制器探测。这是初始化不完整，不能用新的服务包装掩盖。

提取 xhci_prepare_buffers：scratch 和各数据页分别检查，仅补齐缺失页；所有缓冲齐备后才开始 PCI 控制器探测。保留原有长期持有 DMA 页的策略，不新增失败时释放硬件可能使用页面的行为，也不宣称控制器初始化失败已具备完整回滚。

测试提取实际准备函数，覆盖 scratch 加 16 个数据页逐点分配失败、保留前缀、再次准备补齐及重复准备零新增分配，已接入统一宿主入口。xHCI 失败任务排空、virtio RW/DMA/USB 写窗口测试和三种 M2 构建通过。完整套件与真实硬件本轮未执行；宿主存储绑定服务仍待接入，驱动资源生命周期审查继续。

## 宿主块设备绑定与关闭服务接入

host_block_binding 将块访问契约、驱动选择和关闭回调作为一个绑定持有。krnl/devices/host_block.c 保持原 ATA 优先、xHCI 回退顺序，探测成功才发布绑定；关闭失败保留绑定供重试，成功清空。驱动探测和缓存分配继续归内核管理，关闭不承诺释放长期 DMA 池。当前服务只支持串行的单一绑定。

正式及 quiet 持久化适配改用 host_block_bind/close，早期 boot_store 整体转交 VM 并清空源对象，热重启继续保留绑定。释放流程先排空请求再关闭，关闭失败不继续释放 Guest 内存。HV 不再直接选择或关闭 ATA/xHCI；xHCI 延迟服务及诊断调用仍保留。

绑定测试链接真实宿主服务，覆盖失败探测不发布、ATA 优先与 USB 回退、拒绝重复绑定、整体转交、关闭失败重试及按实际驱动关闭。绑定、头文件隔离和三配置安装/注册测试通过，绑定测试已接入统一宿主入口。三种 M2 构建日志均到达 EFI 产物生成；扩展后的完整宿主入口结果另行记录。

下一处边界需要明确异步服务语义：现有 syle_xhci_service 的 false 表示仍有工作（也可能是拒绝重复提交），不是一般 I/O 失败；回调可跨调用挂起并继续使用 Guest 队列。抽取接口时必须保留提交、继续、排空和回调生命周期，不能仅将它包装成同步块读写。

扩展后的完整宿主入口已执行完成，退出码 0，日志 `/tmp/syle-hv-block-service-contracts.log`。覆盖新增绑定、调试边界、xHCI 缓冲重试、虚拟磁盘与固件内存/指令测试；绑定测试另补充驱动关闭计数断言并单独执行通过。本轮验证不包含真实 VMX、Guest 或物理存储运行。

## 延迟块任务通过绑定执行

host_block_binding 增加可选协作执行回调及 pending/servicing 状态，host_block_service 明确返回拒绝、未完成或完成。首次传工作函数、后续传 NULL 继续，拒绝重复提交和回调重入；任务挂起或正在执行时禁止关闭。完成只代表工作函数返回，I/O 成败仍由工作函数记录，不能由调度返回值推断。调用者必须保持回调访问的 VM、队列和内存有效，仍限制为串行单绑定。

正式与 quiet 适配不再直接调用 syle_xhci_service，是否启用延迟队列改为检查绑定的执行能力。xHCI 的协程、时间片和物理事务实现保持不变，诊断接口仍直接引用驱动。现有故障诊断可能从驱动侧先排空任务，下一次宿主继续调用会确认完成；宿主绑定不会在此前提前允许关闭。

真实宿主服务配合模拟驱动的测试覆盖多次挂起、完成、立即完成、空闲继续、重复提交拒绝、回调重入拒绝、未排空关闭拒绝和完成后关闭。绑定、头文件隔离及三配置安装测试通过，默认、Windows 并行 nested、runtime 并行 nested 三种完整 M2 构建通过。未重跑完整宿主套件，未验证真实协程切换、物理存储或 Guest 执行。

## BOT 性能诊断归宿主服务

USB BOT cost 的读取和格式化从 firmware_boot_perf.inc 移入内核块服务，HV 不再包含 usb_bot_cost、操作枚举或采样接口的使用。host_block_report_cost 接收绑定、代次和采样时间，在宿主输出原有 PERF.USB 字段；同一批记录使用同一传入时间戳，不再逐操作读取 TSC。写命令计数也通过绑定查询，不支持的绑定返回 false 且不改输出值。关闭的绑定不会继续读取统计。

测试链接真实格式化实现，检查 USB 记录的代次、时间、数量、字节数、屏障与失败字段，以及空统计不输出、ATA/关闭绑定不采样、计数查询不支持时保留输出。定向绑定和头文件隔离测试通过，默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。最后仅将日志头文件包含移至文件顶部并重跑绑定测试通过。完整套件及真实 Guest 本轮未执行。

仍有直接 xHCI 日志落盘、失败报告、鼠标输入和启动设备 BDF 查询；这些操作各有宿主日志、输入与设备归属语义，不能因统计格式化迁移完成就宣称物理驱动边界已清除。

## 宿主指针输入与虚拟 PS/2 分离

新增 host_pointer 公共接口，提供三个按钮和有符号相对位移，明确 X 向右、Y 向下、非阻塞消费及无数据时不修改输出。内核适配从 xHCI boot mouse 报告解码并屏蔽未定义按钮位。虚拟 AUX 包构造、Y 轴转换、控制器命令及 IRQ 行为仍留在 HV；管理菜单使用同一输入接口，保留切入宿主地址空间的要求。当前仍是串行单消费者模型，不提供多 VM 输入分发。

HV 内已无 syle_xhci_mouse 调用。新增源文件接入 M2 内核源集和两份历史 persistent Make 规则；历史镜像未重建。宿主输入测试覆盖按钮屏蔽、位移边界、空读保留输出和一次消费，并执行原 PS/2 控制器测试。原测试夹具仍使用迁移前的 active_apic，导致编译失败，已同步为 firmware_vm.bsp.firmware_apic。输入测试接入统一宿主入口；本轮单独执行通过，firmware_boot_cpu 组及三种 M2 构建也通过。完整套件和真实 USB/Guest 输入未执行。

## 日志持久化与存储失败报告通过宿主接口

host_log.h 增加 M2 正常检查点及故障检查点。实现保持现有 xHCI 日志写入与排空行为；正常检查点只在存储空闲或其活动任务内执行，故障检查点只能由协调者调用，先以既有时间预算排空挂起任务，再持久化日志。接口明确排空会执行保留的回调，VM/队列/内存必须保持有效；返回 false 时仍由调用者决定 EFI 等回退。驱动故障详情通过对应块绑定报告，ATA 或已关闭绑定不读取无关 USB 状态。

正式运行器、管理与性能片段改用公共接口，移除 persistent 和 Windows IRQ 片段的 xHCI 私有包含；运行器与 firmware 共享片段已无 krnl 私有头文件引用。PCI 直通内启动设备 BDF 查询仍直接依赖 xHCI，不宣称整个 HV 已无私有依赖。

测试验证普通/故障检查点独立分派和结果传播、按绑定输出故障详情。另扩展真实 xHCI 协程测试：经公共块服务启动任务，故障侧排空后宿主 pending 仍保留，直到公共继续调用确认完成才允许关闭。该测试在宿主切换真实任务栈，不执行物理控制器或 Guest。定向测试及默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过；完整宿主套件本轮未重跑。

## 原生启动存储控制器查询归宿主

新增 host_block_boot_controller，以独立的 segment-0 BDF 值返回当前原生启动存储控制器快照。实现继续查询内核 xHCI 后端，不从 HV 绑定副本推断驱动状态；未就绪时不发布输出。接口明确目前覆盖原生 USB 后端，KVM 专用 ATA 不在原生直通路径内，也不将单个控制器快照称为完整 PCI 归属表。

PCI discovery_context 保存该公共快照，host-storage 排除仍在 BAR 探测、复位和设备分配之前，匹配的 bus/device/function 条件不变。删除最后一处 HV 产品源码的 xHCI 私有引用与直接调用。测试覆盖成功查询、未就绪保留输出及 NULL 拒绝；块服务、PCI BAR/MSI-X、PCI 枚举和 xHCI 排空测试通过，三种 M2 构建通过。没有执行真实 PCI 设备分配，未重跑完整宿主套件。

剩余依赖检查发现 pci_passthrough.c 仍包含 krnl/devices/vtd_iommu.h，而该头文件又导入 hv/firmware_memory.h。下一步应以明确的 DMA 映射输入描述替代该反向内存对象依赖；历史 cache 探针中的 SMP 私有头引用也仍保留。

## DMA 映射输入与 HV 内存对象解耦

公开 host_dma.h 提供设备 BDF、DMA 地址区间和宿主物理页数组，替代 VT-d 接收整个 firmware_memory。HV 装配现有低端 RAM 与可选高端 RAM 两个区间，并在入口拒绝隔离内存；内核借用数组完成页表构建，不保留 HV 对象。调用者仍负责背页固定、设备停止与整个 DMA 生命周期。PCI 直通不再包含 VT-d 私有头文件，接口名称统一为 host_dma_*。

页表构建保留共享三层/四层根和读写权限，取消 FWM 宏及 fwm_page_gpa 依赖。显式支持有序、不重叠、2 MiB 对齐且页数为 512 倍数的区间，IOVA 上限保持原 8 GiB；构建前拒绝零页、未对齐或超出 52 位地址字段的宿主页。未映射的 PCI 地址空洞继续保持为空。

测试提取真实校验及页表构建代码，验证非连续宿主页、4 GiB 高端区间、空洞、重叠/未对齐/越界拒绝，以及每个分配点失败不发布部分根。该测试不声称分配失败已回收资源。已加入统一宿主入口，定向 DMA 与 PCI 测试、三种 M2 构建通过；完整套件和真实 DMA 未执行。

生命周期审查确认：旧实现页表分配没有失败回收，host_dma_disable 仍忽略硬件停止超时，接口明确尚不承诺这两项。内核还包含 hv/pci_dma_scope.h，后续应继续拆出宿主侧拓扑/作用域解析，并修复关闭与资源回收的安全顺序。

## DMA 关闭超时保留与管理层失败传递

host_dma_disable 改为返回成功/失败；单元停止超时保留 enabled 和集合，已确认停止的单元不重复操作。初始化在尝试单元前登记状态，在控制寄存器操作前标记待停止，覆盖使能命令超时等部分状态；失败后交由调用者先停止设备，再清理 DMA，不再内部直接吞掉关闭失败。

pci_pt_shutdown 先确认设备静止，再确认 DMA 停止，全部成功才清除设备 active、IRQ 分配和整体归属。PCI 部分初始化保留 any_active 至清理成功，并拒绝在残留状态上再次初始化；准备运行时发现初始化失败且仍有残留即返回失败。管理释放及关机路径检查关闭结果，失败保留 Guest 内存；管理释放检查现覆盖所有持久化配置，Windows 热重启仍按原规则保留域。

测试提取真实 DMA 与 PCI 关闭函数，验证设备静止失败零寄存器操作、部分停止、超时保留设备和 IRQ 归属、跳过已停止单元的重试、成功后幂等调用及缺失寄存器状态拒绝。DMA 映射、PCI BAR/MSI-X 和安装/注册测试通过。默认/runtime 构建通过；Windows 初次因 dangling-else 警告失败，补显式括号后重新构建通过。未重跑完整套件或真实硬件，页表分配跟踪与释放尚未实现；本轮不宣称完整 DMA 生命周期已完成。

## DMA 页表分配登记与重试回收

VT-d 增加有界页面账本，容量按现有最大映射范围、根/目录和每单元设备上下文数量计算。每次分配在映射之前登记，映射失败仍保留所有权，不再丢弃释放失败。硬件停止全部确认后才逆序释放页表；PMM 拒绝释放时保留当前及更早的记录，重试不重复释放已经成功回收的页。直接映射无需另行撤销页表映射，控制寄存器 MMIO 映射生命周期保持原样。

host_dma_active 同时表达硬件单元或待释放页的存在，只有页分配、尚无单元时也阻止新域覆盖。初始化失败仍通过 PCI 调用方先停止设备再关闭宿主 DMA；不把 enable 返回 false 当成已自动回滚。页表构建、上下文表和默认直通表都经过同一分配入口。

生命周期测试现提取真实分配/释放及关闭实现，验证停止超时零释放、释放部分成功后失败保留与重试、映射失败保留、PMM 分配失败、容量耗尽前拒绝新增分配，以及页面残留时的 active 状态。相关 DMA/PCI 测试和三种 M2 构建通过。完整套件和物理 IOMMU 尚未验证；本轮证据覆盖资源记账及停止结果传递，不替代真实硬件静止、缓存与 DMA 排空验证。

## DMAR 作用域解析归内核及回归入口扩展

pci_dma_scope.h 从 HV 移至 krnl，只保留宿主配置读取回调类型，不再导入 HV 的 pci_discovery.h。解析算法不变，头文件明确调用者必须先校验完整 scope 位于可读 ACPI 记录范围内。VT-d 两个调用点原本已检查长度；当前 VT-d 实现及作用域头文件已无 HV 包含。原 PCI 枚举测试继续使用迁移后的实际实现。

扩展统一宿主入口，加入此前单独运行的 PCI 枚举、BAR/MSI-X 与 xHCI 故障排空测试，连同近期新增的块绑定、指针输入、DMA 映射和生命周期测试一并回归。本轮默认 M2 构建通过；作用域移动不改变配置行为，未重复构建其他两配置。

扩展后的完整宿主入口执行完成，退出码 0，日志 `/tmp/syle-hv-host-boundaries-full.log`。日志确认上述新增测试实际执行通过，末尾 Linux EPT 所有权/空洞测试也完成。本次仍是宿主模型、真实协程栈测试及编译验证，不包含真实 IOMMU、Guest 或缺少固定输入的独立硬件验收。

## PS/2 控制器状态归属 VM

新增 devices/ps2.h 声明控制器/AUX 状态和针对指定对象的复位函数。移除 win_ps2 全局对象，I/O、轮询、性能统计及管理菜单读取统一使用 firmware_vm.devices.ps2。统计字段作为设备状态固定存在，采样仍由原性能配置控制；复位默认值与数据转换规则不变。

检查发现原管理快照没有 PS/2 状态，现加入 vm->devices.ps2，使暂停凭据覆盖命令阶段、待回送数据和 AUX 队列。鲜域初始化继续在原时机调用控制器复位。此轮仅落实状态所有权与快照覆盖，I/O/IRQ 适配仍通过单 VM 全局位置访问，Windows 配置命名、物理 PS/2 桥接与完整设备能力模型尚待整理。

原控制器应答、输入路由、IRQ 遮罩与复位隔离测试通过，增加两个设备状态对象的独立复位和活动设备状态清除断言；宿主指针、三配置安装/注册测试及三种 M2 构建通过。未重跑完整宿主套件，未验证真实暂停恢复或 Guest 输入。

## AUX 命令与数据包操作脱离运行器

devices/ps2_aux.h 接收显式 ps2_controller_state 和可选 ps2_motion，处理既有鼠标命令、参数状态及三字节数据包，不包含宿主输入、VMCS、IRQ 或全局 VM 依赖。运动样本以 Y 向上表达，运行器负责从宿主坐标转换；读取数据命令仅在未等待参数时消费宿主样本，无样本时保留按钮并返回零位移。控制器端口访问和中断路由继续由原适配负责。

保持原命令行为：采样率/分辨率/缩放标志仍按旧模型记录和报告，尚未引入实际频率调度、分辨率换算或 2:1 缩放，不宣称鼠标硬件语义已补齐。数据包调用方仍需保证队列有三字节空间。

新增纯设备测试覆盖独立状态、参数接续、远程数据包和符号边界、状态报告、默认值与复位、未知命令，接入已有宿主指针测试入口。原 PS/2 适配行为测试与三种 M2 构建通过；完整宿主套件及真实 Guest 输入本轮未执行。

## PS/2 控制器端口逻辑显式化

devices/ps2_controller.h 接收设备状态、端口/方向/数据、参考时间、观察开关及带上下文的宿主回调。初始化排空、控制器应答、命令参数、数据读取及 AUX 路由移入该层；不再直接依赖 VM、Windows IRQ、VMCS 或性能编译宏。当前回调仍桥接现有物理 PS/2 读写及宿主指针接口，IRQ 清除由运行器实现。轮询与 IRQ 路由待继续整理。

win_ps2_io 保留退出资格和长度检查，调用设备操作成功后更新输入 RAX，再提交 RIP。未改变原有副作用顺序：清除 IRQ 失败可能已消费数据，但未发布 RAX/RIP；RIP 提交失败则设备和 RAX 已改变。设备接口明确失败要求调用者隔离，不能重放，并要求串行、不重入的回调。

新增适配故障测试覆盖上述两种失败阶段；既有控制器、AUX、宿主输入及安装/注册测试通过，三种 M2 构建通过。最终仅调整缩进和回调注释。完整宿主套件及真实 Guest 本轮未执行，不能将此接口抽取视为完整指令事务回滚或通用物理输入隔离已完成。

## PS/2 输入轮询与平台 IRQ 路由分开

ps2_controller_poll 显式接收设备状态、输入回调、参考时间/间隔和观察开关，输出键盘/AUX 两个设备中断请求位。不进行 IOAPIC 遮罩判断，也不调用平台引脚。运行器保留原 10000 单位间隔与 IRQ 1/12 路由，逐引脚应用当前遮罩和错误返回。未到轮询时刻时不触碰输出、输入源或路由，保持原行为。

输入积压、回复优先级、流式/远程/禁用模式及键盘就绪观察均由独立设备状态决定，不再读取全局 VM。新增纯设备测试验证独立回调上下文、时间门控、队列积压时不重复消费、控制器回复优先、模式门控及中断请求位。宿主输入、原适配、AUX 与轮询测试及三种 M2 构建通过；完整套件和真实 Guest 未执行。平台 IRQ 回调失败后的隔离责任保持不变。

## 物理 i8042 端口访问归内核

新增固定的 host_i8042_status/read_data/write_command/write_data，端口 0x60/0x64 的 inb/outb 和输入缓冲等待当时移至 `host_i8042.c`。HV 平台适配只负责将已验证的控制器操作转发到对应接口，不提供任意宿主端口访问。管理菜单和虚拟控制器继续共享现有串行输入策略，命令过滤、复位/A20 隔离与操作顺序不变。

明确保留的限制：原实现最多等待 100000 次后无条件写出，当前接口也不返回忙超时或设备接受确认。后续应沿设备回调与管理菜单路径补齐失败传播，不能把这次归属迁移当成可靠写入协议已经实现。

源文件接入 M2 内核与历史 persistent Make 规则。宿主指针、PS/2 适配、AUX 和轮询测试通过，三种 M2 构建通过；测试不执行物理端口指令，历史镜像、完整套件与真实输入设备未验证。

## i8042 写入忙超时向上传递

宿主命令/数据写接口改为 bool，最多检查 100000 次状态；仅在输入缓冲空闲时输出，持续忙则返回 false 且本次不发字节。返回 true 只确认端口输出，不代表设备应答。虚拟控制器写回调与模式设置检查每一步结果，双字节命令在前一步失败后不继续，端口操作失败不提交 RIP。管理菜单的键盘配置和启用写入也检查结果并进入既有失败处理。

保留部分副作用：前一个命令字节可能已经写入，模式状态可能已更新；失败要求停止并清理，不能自动重放整个序列。未增加设备应答读取或虚拟输入源回退；状态持续返回忙或 0xff 的物理控制器现在会明确失败。

宿主测试提取实际等待/写入决策函数，用模拟状态与输出验证持续忙零输出、最后一次采样就绪以及立即输出；适配测试覆盖初始化与物理 AUX 双字节序列逐写失败后停止和零 RIP 提交。相关输入/控制器测试及三种 M2 构建通过，宿主等待测试加入统一入口。完整套件、真实 EC/i8042 与管理菜单硬件场景本轮未执行。

## IOAPIC 设备状态从运行控制中分离

windows_irq 同时持有 VM 的 IOAPIC 与 BSP 运行适配字段。本轮将 io、ID、目标和投递模式迁入 VM.devices.ioapic，类型由 devices/ioapic_state.h 声明；TPR shadow 页面/指针、阈值、执行控制与统计暂留原适配，未混入设备对象。

MMIO、引脚更新、BSP/AP EOI、PS/2 路由及诊断改用同一 VM 成员。原 reset 时机保持不变，回调 context 绑定到稳定的成员地址；管理快照增加完整 IOAPIC 成员，原 windows_irq 快照继续覆盖剩余执行字段。多 vCPU 路由适配仍访问单 VM 全局，尚未全部改成显式上下文。

PS/2、安装/注册、nested LAPIC 转移和 Guest IOAPIC 极性/Remote IRR/EOI/边沿投递测试通过，三种 M2 构建通过。未重跑完整宿主套件或真实中断投递；此轮没有修改 IOAPIC 寄存器语义，也未重构 TPR shadow 的资源生命周期。

## IOAPIC 投递绑定所属 VM

IOAPIC enqueue 的 context 改为稳定 VM 指针，回调从该对象取得引脚、目标/投递字段以及 BSP/AP LAPIC；动态 CPU 数配置也从该 VM 取得数量，固定配置保留原上限。回调不再使用全局 firmware_vm 或全局 firmware_lapic 来选择目标。复位时绑定更新为 VM 地址，管理快照继续覆盖该稳定绑定。

测试提取正式回调并连接实际 IOAPIC、Guest APIC 和 LAPIC 实现，验证两个 VM 对象的独立物理投递、逻辑目标、广播、最低优先级选择，以及目标拒绝时不置 Remote IRR。测试加入统一宿主入口，单独执行及三种 M2 构建通过。性能观察回调仍属于原运行器，其他平台路由及正式后端仍是单 VM；未重跑完整套件或真实多核投递。

## TPR shadow 统一归 vCPU 及清理修正

BSP 的 shadow_page/shadow/threshold 和 AP 的 tpr_page/tpr_shadow 收入 firmware_vcpu_execution.tpr，类型记录 VMX 虚拟 APIC 页面、TPR 字节指针及阈值。绑定、读回、CR8/MMIO 同步和跟踪路径改用对应 vCPU 成员；BSP 管理快照显式增加 tpr，AP 已由整体快照覆盖。此轮不改变 VMCS 写入或优先级算法。

释放统一使用 vcpu_tpr_release：调用者先完成 VMCS 脱离，释放失败保留所有字段，成功撤销页面和借用视图。修正 AP 释放原先错误地受 SYLE_WINDOWS_EXIT_PROFILE 限制的问题，改为与 Windows 分配条件一致；串行 AP 清理成功释放 VMCS 后立即清空其页号，避免后续 TPR 释放失败重试时再次清理已释放 VMCS。

新增失败保留、重试成功、记录独立与幂等释放测试并加入统一入口；运行优先级及安装/注册测试通过。默认、Windows 并行 nested、runtime 并行 nested 和额外 Windows 四 vCPU 串行构建通过。最初串行命令使用不支持的 Windows 两 vCPU 参数，被构建入口拒绝后改为支持的四 vCPU。未重跑完整套件，未验证硬件 VMCS 脱离或原生 CR8 执行。

## TPR shadow 绑定操作归 VMX 架构层

arch/x86/vmx/tpr_shadow.h 显式接收资源记录、primary 能力、初始优先级及带上下文的分配/映射/VMCS 读写回调。保留原能力判断、页面清零和三次 VMCS 写入顺序；失败保留已分配页，完整成功才发布 TPR 字节指针，并使软件 threshold 与写入 VMCS 的零值一致。复用旧页仍要求调用者已进入合法的停止/复位边界，失败不自动回滚 VMCS 或再次进入 Guest。

BSP/AP 使用同一操作，运行器仅提供现有内存和 VMCS 回调，控制位变换也共用架构函数。测试覆盖能力拒绝时零访问、读取/分配/映射及逐个 VMCS 写入失败、清零与优先级位置、复用页面不重复分配和阈值同步；TPR 释放及运行优先级测试通过。测试初稿缺少函数结束括号，修正后重新执行通过；三种 M2 构建通过。完整套件及硬件 VMCS 未执行。

## 原生分页控制状态归 vCPU

将 BSP 的 windows_irq.native_paging 和 AP 独立字段统一为 execution.native_paging；BSP 快照显式覆盖，AP 沿用整体快照，复位时机保持原样。arch/x86/vmx/paging_controls.h 接收固定 CR4 能力、必须置位的 primary 控制、允许原生执行的控制集合与 VMCS 回调，保留原 PGE 检查及两次写入顺序。

硬件必需控制位不会被清除，只有 CR4 mask 和 primary 控制均更新成功才发布 enabled；不支持时是未启用的成功返回。并行配置允许的控制集合仍在运行器明确装配，架构层无 Guest 或并行配置宏。部分写入失败仍要求调用者隔离，未添加隐式回滚或盲重试。

新增能力无操作、非法初始 mask、逐读/写失败、保留必须位及成功后幂等测试，加入统一入口。定向测试、运行优先级、安装/注册和三种 M2 构建通过。未重跑完整宿主套件或真实分页控制切换。

## 移除剩余 windows_irq 全局对象

此前设备、TPR 资源与分页状态已分别归位，本轮将剩余 staged/accepted/eois、active 和 native_pause 收入 VM.interrupts。该对象只描述运行路径接管、现有共享执行策略和观察计数；active 不代表 HV 实例启用或 VMCS 所有权。原有计数来源、复位及能力判断不变，管理快照改为显式访问传入 VM 的成员。

运行器、AP 路径、PS/2 路由、性能输出及对应测试夹具全部更新，原 windows_irq 对象已删除。平台回调仍有全局单 VM 适配，不据此宣称支持多 VM 并发。PS/2、运行优先级、nested LAPIC、安装/注册测试以及三种 M2 构建通过，完整宿主回归正在固定脚本上运行。

完整宿主入口随后完成，退出码 0，日志 `/tmp/syle-hv-irq-state-full.log`，包括近期加入的 IOAPIC 上下文、TPR 绑定/回收、分页控制和 i8042 超时测试。证据仍限宿主模型与编译，真实 Guest/VMX 未执行。剩余全局状态包括调试寄存器模型、ROM/MMIO 事务及部分设备适配标志，后续继续按实际所有者迁移。

## 调试模型归对应 vCPU

正式和 quiet 运行器的 fdr_bank 收入 execution.debug_read，BSP/AP 的 fbd_bank 统一为 execution.debug。前者记录固定只读模型的 VMCS 准入与永久失败，后者保存可写启动寄存器，两者契约不同，本轮没有混为一个寄存器模型。native guest_dr6 继续按原生入口 ABI 保存。

复位、异常失败传播、管理快照及 nested 上下文的借用指针改为引用对应执行对象，稳定对象生命周期与原调用顺序不变。独立历史 firmware_ovmf_irq_observe 实验仍保留自身模型；没有扩大任何调试指令或断点支持范围。

固定只读和可写调试模型的失败/重入测试、安装/注册测试通过，并把两组调试测试加入统一宿主入口。默认构建通过；两种 nested 构建暴露 AP 指针仍引用旧成员，更新为 ap->execution.debug 后重新构建通过。完整套件、quiet 历史镜像及真实调试异常本轮未执行。

## ROM 观察状态与一次性事务归 VM

正式及 quiet 运行器的 VARS/CODE 地址/原值/阶段和 VARS dirty 事务收入 VM.rom，由 firmware_rom_observation 明确标为历史受限模型。该模型只接受固定位置的 0x50/0x70 写入，不是完整 NOR/CFI 闪存设备，未因此迁移扩大能力或改成宽松放行。独立旧观察实验继续保留自己的模型。

管理快照此前未包含这些状态，现覆盖完整 VM.rom；鲜域清零统一作用于该对象，仍要求 VMCS、存储及内存全部释放后执行。事务中的计划和回调指针随稳定 VM 地址持有，未在操作途中搬移或重置一次性状态。

VARS/CODE ROM 和 dirty 集成测试验证不可变背页、EPT/Guest 权限、CAS/采样/RF/RIP 失败及一次性状态，通过后将三组加入统一宿主入口；安装/注册测试和三种 M2 构建通过。未重跑完整套件、quiet 历史镜像或真实 Guest。该历史协议限制仍需独立梳理并以正式设备语义替代，当前仅完成其所有权和快照归位。

## 固件 APIC 一次性事务归 vCPU

正式和 quiet 运行器的 accessed/SVR dirty 事务从全局对象迁入 BSP execution，与其使用的寄存器、固件 APIC 和 VMCS 保持同一归属。管理快照新增两个事务，鲜域清理由完整 BSP 清零覆盖，仍只在执行和 VMCS 资源释放后重置。AP 共享类型但未因此启用这些受限路径。

计划保存的 live_memory/live_exit 是同步 apply 的借用视图；消费后不可在调用返回后重新验证或重放。原来的精确指令、固定地址、A/D 位 CAS 和失败锁存契约不变，这些历史模型仍需后续替换，迁移不表示通用 APIC MMIO 语义已完成。

两组 APIC 事务及安装/注册测试通过，默认、Windows 并行 nested、runtime 并行 nested 构建通过。首次构建输出目录已存在，构建入口拒绝后使用新目录完成；完整宿主回归正在运行，quiet 镜像及真实 Guest/VMX 未验证。

完整宿主回归随后退出码 0，日志 `/tmp/syle-hv-apic-vcpu-20261201b-full.log`，包含此前调试及 ROM 状态迁移。回归结束后将已单独通过的两组 APIC 事务脚本加入统一入口；未再次执行整套入口。

## TPM 与 cache 执行记录归 vCPU

TPM absent 只有指令提交失败锁存，不持有实际 TPM 设备状态，因此收入 execution.tpm_absent。BSP 和 AP 的 fwb_state 统一归 execution.cache，BSP 原单次尝试标志归 execution.cache_attempted。管理快照新增 BSP 三个字段，AP 继续由整体快照覆盖，鲜域由 BSP/AP 执行对象清零。正式和 quiet 运行器已更新；独立历史观察实验保留原状态。

正式 cache_maintain 不再以空 context 隐式选取 BSP 标志，要求调用者明确提供尝试记录；BSP 传入持久成员，AP 保留原每次调用的局部 attempted。原 BSP 一次尝试、AP 每次准入和 Windows barrier 路径的差异没有在此轮统一，需继续审查缓存域所有权和直通设备约束；迁移不构成物理缓存维护的安全准入证明。

TPM absent 事务、WBINVD 事务、三配置安装/注册测试通过；默认、Windows 并行 nested、runtime 并行 nested 构建通过。两组事务测试加入统一宿主入口，脚本语法检查通过。上一轮完整宿主回归通过，本轮未重跑完整套件、quiet 镜像或真实 Guest/VMX。

## 无 Guest 的 CPU 会话获取入口

新增架构层 lvh_open_cpu，在已满足宿主 VMXE/CPU 固定及独占分配契约时读取能力、捕获宿主状态、分配初始化 VMXON 页并启用 VMX。此阶段不要求 Guest RAM、EPT 或 VMCS，不发布 ready；以 detached 的空 VMCS 状态衔接已有 fwh/lvh_rebind_vmcs。获取失败保留页面，调用者通过 lvh_close 完成清理，不能丢弃部分上下文。

该边界没有 Guest 页所有权清单，依赖宿主分配器提供独占页面；后续 VMCS 绑定继续检查 VMXON 与 Guest 的重叠。不能用 CPU 能力检查替代所有权验证。原合并 opener 保持原行为，正式后端尚未切换到此入口。

固件宿主测试新增无 Guest 获取、26 个逐阶段失败、页面保留、VMXOFF/释放失败重试以及首次 VMCS 绑定/释放；原 111 个 VMCS 重建故障位置与 128 个合并打开故障位置继续通过。Linux 宿主模型、HV 实例资源/管理测试和三种 M2 构建通过；固件宿主脚本加入统一入口，语法检查通过。本轮未执行完整套件或真实 VMX。

正式接入仍需同时处理四处依赖：后端绑定所借用的 native 状态地址与宿主状态契约；fmg_fresh_domain 对 host_pool.bsp 的清零；VM 页数基线与实例 VMXON 页的核算；AP FMP_CLOSE 从 VM 释放路径移至实例释放路径。不能仅删除 fmg_release 中的 VMXOFF 就宣称生命周期已经独立。

## 原生后端允许空闲 VMXON 会话捕获宿主状态

检查正式接入路径发现，原生 backend capture 无条件拒绝 active CPU，使此前模型测试支持的 CPU-only acquire 后 VMCS 绑定在原生后端无法成立。改为显式 lvb_capture_idle 准入：必须已绑定、没有 current VMCS、所有曾加载 VMCS 均已清除，且 active/root 状态一致。允许保留 VMXON 的空闲会话，仍拒绝非当前但未 VMCLEAR 的活动 VMCS。原有 CPU/执行权限、VMXE、寄存器和描述符验证保留。

新增测试直接调用正式准入函数，覆盖 fresh/retained 两种空闲状态、current、非当前活动集合、最后一槽残留、未绑定及矛盾的 root/active 状态。该测试与固件宿主获取/重建故障测试通过，测试接入统一宿主入口。默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过；未执行真实 CPU 捕获或完整宿主回归。

同时确认 backend 回调 context 指向宿主 backend 自身，MSR 读取不借用某个 VM 的 native 对象。因此保留 CPU 会话的主要后续改动集中在 fresh-domain 清零、CPU 启用/关闭的管理归属和 AP mailbox 生命周期，而不是替换 backend 的 VM 指针。

## 宿主 CPU 清零与 VM 鲜域初始化分离

fmg_fresh_domain 不再直接清空 BSP backend/host/ops/control。现有生命周期仍在创建前调用 firmware_cpu_reset_closed，但该操作独立于 VM 初始化，并拒绝未完成 CR4 恢复、活动 VMXON、残留控制页、当前/非当前活动 VMCS、ready 或 quarantine 状态；拒绝时不修改任何字段。调用者仍负责原生状态恢复与执行排空，字段检查不替代硬件停止证明。

AP 启用 VMXE 后明确置 control.vmxe_changed，关闭只在该标志存在时恢复 CR4，读回失败保留标志供重试。完成关闭与恢复后同样使用受检清零，替代仅清 backend 的旧操作。保存过一个 CR4 值不再被当作本次修改 VMXE 的凭据。

CPU 会话测试覆盖十一种未清理状态下的无修改拒绝、成功清零和幂等；AP 关闭测试提取正式函数，仅替换特权 CR4 指令为模拟读回，覆盖 owner/detach/close/恢复失败、重试、幂等及未修改不恢复。两组测试、固件 VMCS 故障测试、安装/注册和三种 M2 构建通过。完整宿主入口正在运行；真实 VMX/CR4 路径未执行，正式 CPU 生命周期仍归原 VM 清理路径。

完整宿主回归随后退出码 0，日志 `/tmp/syle-hv-cpu-reset-20261201f-full.log`，覆盖此前 TPM/cache、CPU-only 获取、空闲 capture 及本轮会话清零。回归结束后将单独通过的 AP 关闭测试加入统一入口，未再次执行整套入口。

进一步确认启动顺序：krnl/boot/main.cpp 在 ring3_start 前调用 hv_enable，而物理 AP 当前在 ring3.c 准备用户地址空间时才由 firmware_managed_host_start 启动。实例获取 CPU 池前必须处理这项顺序依赖，同时保留 AP 启动与用户页表建立的约束。

## HV 启用移至管理运行环境准备完成后

从 krnl/boot/main.cpp 的注册后立即启用，改为 Ring 3 的 runtime（现见 [ring3.cpp](../../krnl/user/ring3.cpp)） 在进入用户管理程序前启用。此时物理 AP 已在 ring3_start 中上线，代码别名封印、管理页表/栈切换、CR0/CR4 设置以及用户异常入口安装均已完成。初始安装仍只注册后端；启用失败继续 panic，禁止进入用户态。仅 SYLE_FIRMWARE_MANAGED 配置调用此入口，普通 Ring 3 诊断不额外启用 HV。

新增测试提取正式 runtime 函数，模拟异常设置、页分配与用户入口，验证管理配置的启用位置、失败不进入用户态，以及非管理配置不调用启用；安装/注册测试与三种 M2 构建通过。测试接入统一宿主入口，语法检查通过；本轮未重跑完整套件或真实启动。资源回调仍未注册，后续需接入 CPU 获取/释放并调整 VM 页数核算和 AP 会话保留。

## 正式后端接入实例 CPU 资源生命周期

正式安装注册 fmg_resources 和稳定 host_pool 上下文。hv_enable 的获取回调进入宿主上下文，记录启用前页数基线，绑定并启用 BSP VMXON，再由 AP mailbox 在各拥有者上获取选定宿主 CPU 的 VMXON 会话。FMP_ACQUIRE 与 FMP_OPEN 分开：前者只获取 CPU，后者在已有会话上绑定 Guest 主 VMCS。获取失败保留已建立的会话，由实例 draining 流程调用释放回调。

VM 创建不再清零/重绑宿主 CPU，也不重新执行 VMXON；BSP/AP 使用 fwh_rebind_vmcs。VM 销毁先清除所有 Guest/nested VMCS，再释放各拥有者的主 VMCS，并失效其 EPT，保留 CPU 会话。VM 页数基线现在自然包含启用阶段持有的 CPU 页。HV 停用只有在 VM 清理成功后才关闭 AP/BSP、恢复各 CPU 的 VMXE、受检清零，最后核对启用前页数；任何失败保留实例清理状态，禁止重新创建。

新增 firmware_resources 宿主测试直接编译正式资源回调，以模拟 CPU 操作覆盖串行/并行各获取失败阶段、各关闭失败阶段、VM/host-dirty 排除、部分清理重试和页数不平衡。注册测试增加 DESTROY 后再次 CREATE，验证不重新获取/关闭实例资源，随后 disable/enable 和管理退出才关闭/重新获取。CPU 关闭、清零与固件 VMCS 获取/重建测试通过。默认、Windows 并行 nested、runtime 并行 nested 及 Windows 四 vCPU 串行构建通过；测试初稿的误导缩进警告已修正后重跑。完整宿主回归正在运行。

证据仍限宿主模型与构建；真实 VMX 的 CREATE/DESTROY/disable/re-enable、Guest 启动和 DMA/中断交互未验证。物理 AP 线程和栈仍是内核的一次性服务，HV 停用关闭虚拟化会话但不下线物理 AP；不据此宣称 CPU 热插拔、跨 CPU 迁移或多 VM 已实现。

完整宿主回归随后退出码 0，日志 `/tmp/syle-hv-instance-cpus-20261201h-full.log`，包含本轮资源回调与跨 VM 保留测试。构建完成后仅更新生命周期注释和说明文档，未改变执行代码。

## VMXON 与当前 VMCS 的读取边界

CPU 会话保留后，cpu.active 不能再作为诊断读取 VMCS 的充分条件。正式串行 rd 从直接 VMREAD 改为 lvb_read，与并行 BSP 路径共用后端的已绑定、活动 CPU、当前 VMCS 和 VMXE 检查。lvb_read 使用临时值接收硬件结果，只有成功才发布输出，避免失败时覆盖调用者保存的值。

管理诊断使用 fmg_vmcs_selected，根据当前选择的 vCPU 找到 BSP 或远端宿主会话；没有当前 VMCS 时不输出 Guest 字段。允许诊断选中的 L2 VMCS，而不把“必须等于 BSP 主 VMCS”作为错误限制。CPU 关闭和 EPT shootdown 继续按 CPU 会话活跃状态判断，其语义未改。

新增测试提取正式 VMREAD 函数，仅替换特权读取指令，验证无当前 VMCS 等早期拒绝、硬件读取失败不发布以及成功发布；诊断测试提取正式选择函数，覆盖串行/并行、BSP 与远端选择、空闲 CPU 和越界选择。两组测试、已有 capture 准入测试及默认/Windows 并行 nested/runtime 并行 nested 构建通过，测试加入统一入口。未重跑完整宿主套件或真实 VMREAD。

## WBINVD 的 nested 退出归属先于模式与配置处理

检查缓存路径发现，L1 的 WBINVD exiting 控制此前只在 Windows 长模式分支检查；非长模式可能直接调用 L0 维护，其他配置的长模式则没有共同反射入口。现以 nested_cache_intercept 在所有模式的退出分发前检查 L1 primary 的 secondary-controls 启用位和 secondary 的 WBINVD exiting 位；请求拦截时立即保存并反射退出，不进入本层维护或 RIP 推进。控制字段不可读时停止处理，其他退出不额外读取。

这与 Linux KVM 对 EXIT_REASON_WBINVD 使用 L1 有效 secondary 控制决定反射的实现一致，参考：
https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/b91872c56940950a6a0852e499d249c3091d4284/arch/x86/kvm/vmx/nested.c

测试提取正式判定函数，覆盖控制缺失、两个控制位组合、无关退出和 VM-entry failure reason；WBINVD 既有事务测试及 Windows/runtime 两种并行 nested 构建通过。测试加入统一入口，未重跑完整套件或实际 nested Guest。

同时纠正两条过时说明：firmware_cache_kvm_native.c 已被正式 M2 构建链接，且 fwb_cache_allowed 允许裸机；Windows 的 ordering-only barrier 不能以配置名证明“无直通 DMA”。本轮没有改变这些维护策略，仅修复退出归属并标明真实边界。后续仍需明确 VM/宿主缓存域、设备一致性和跨 CPU 维护契约，统一 BSP/AP/L2 的本层执行策略。

## 严格 WBINVD 事务的重入与失败传播

fwb_state 增加 busy，fwb_apply 在同一状态递归进入时锁存 failed，外层在每次 sample/maintain/write 回调后检查 failed，再决定是否执行后续步骤。回调即使在内部重入失败后返回 true，也不能让外层继续维护或提交 RIP。最终清除 busy，但失败锁存保留；busy 只防同步重入，不提供跨 CPU 并发锁。

测试在前采样、维护、后采样和 RIP 写入四个阶段注入递归调用，验证下一阶段不再执行、失败后重试无效果，以及成功完成后允许下一次独立事务。既有参数准入、回调失败和不可逆维护后的失败测试继续通过，安装/注册与 nested cache 拦截测试通过。默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。

本轮强化的是现有严格事务执行器。Windows ordering-only 分支和 L2 直接维护路径尚未统一使用它；缓存域所有权、RF/中断遮蔽提交和重入事件处理仍需继续收拢，不能据此宣称所有 WBINVD 路径已统一。未执行真实缓存维护或完整宿主回归。

## 缓存副作用与指令提交共用失败保护

fwb_effect 提供外部已验证操作的 effect/retire 执行边界，与严格 fwb_apply 共用 begin/finish 的重入和失败锁存。它不自动建立缓存域准入，也不省略或虚构严格路径的时钟采样；调用者负责原有验证和维护契约。Windows BSP 的排序屏障及 L2 排序屏障/直接维护改用该保护，维护后 RIP/RF/事件提交失败均保留永久失败。

nested_l1_context 新增 cache 记录，独立于每次进入会清零的 entry 和虚拟 VMCLEAR 会释放的 cpu，管理快照包含它。新进入与暂停恢复在切换到 VMCS02 前拒绝失败或忙状态，只有鲜 VM 初始化才清除。L2 非长模式补上下一 RIP 的加法溢出检查。原有两条 L2 路径的写入顺序和事件处理方式保持原样，RF/中断遮蔽与事件提交仍需后续统一。

新增测试提取正式 nested effect/retire/complete 实现，连接真实 fwb_effect，覆盖维护/排序屏障、RIP、RF/入口事件、重入事件各阶段失败，失败后禁止重放，以及回调递归。严格 WBINVD、安装/注册测试及三种 M2 构建通过；完整宿主回归正在运行。未执行真实缓存维护或 L2 进入。

完整宿主回归随后退出码 0，日志 `/tmp/syle-hv-cache-effects-20261202d-full.log`，覆盖最近的 VMREAD/诊断边界、nested WBINVD 拦截和本轮缓存提交保护。

## PAUSE 与 L2 缓存路径共享 VMCS 退休顺序

新增 arch/x86/vmx/retire.h 的 vmx_retire，接收调用者已经验证的 flags/blocking/next-IP、稳定的失败/忙状态及写回调，依次提交 RF、STI/MOV-SS 遮蔽、RIP，保留 NMI 等无关遮蔽位。每次写入后重新检查调用者保护状态；失败由原事务负责锁存。该函数不承担模式、下一 IP、调试或事件准入，不增加执行能力。

fpa_commit 复用该函数，原准入和完成计数不变。L2 长模式 ordering-only 缓存路径在维护前新增 interruptibility 读取，拒绝未知遮蔽、STI/MOV-SS 同时置位及 IF=0 的 STI 状态；维护后通过共享函数退休，再处理重入事件，修正原先 RIP 先于 RF 写入、未清理单指令遮蔽的顺序。NMI 遮蔽保留。

PAUSE 实/保护模式和 CPL3 测试、逐写故障/重入测试通过；nested cache 测试新增 RF+STI+NMI 组合，覆盖五个阶段失败并验证 NMI 保留、RIP 最后和事件提交顺序。严格 WBINVD 与 nested 拦截测试通过。默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。非长模式直接维护及其他旧缓存适配尚未具有相同的完整准入，保持原处理范围；未重跑完整套件或真实 Guest。

## BSP/AP 严格缓存事务使用共享退休函数

新增 fwb_apply_retire，显式接收捕获的 flags/blocking，在维护前验证必要 RFLAGS、单步及 interruptibility 条件，并保存本次退休输入。严格指令字节、原因/资格、CPL、地址和维护准入验证，以及前后两次采样保持不变；最后通过 vmx_retire 提交 RF、单指令遮蔽和 RIP。旧 fwb_apply 作为历史适配保留，要求调用者证明 RF/遮蔽不存在。

正式 BSP/AP 调用新接口。AP 在维护前读取 flags/blocking，同时检查待处理调试、DR7、入口事件和 IDT-vectoring 有效位；读取失败或不支持的状态不会执行维护。BSP 沿用既有总入口验证，未放宽其准入。AP 的 NMI 遮蔽被保留，STI/MOV-SS 遮蔽在退休时清除。

新增严格缓存退休测试覆盖前采样/维护/后采样与三个 VMCS 写入的六阶段失败、每次写入重入、NMI 保留和非法状态在副作用前拒绝；旧 WBINVD 与 nested 提交测试通过，新测试加入统一入口。默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过。Windows BSP ordering-only 和 L2 非长模式路径仍有独立的验证范围，缓存域维护策略尚未统一；未执行完整宿主套件或真实缓存维护。

## 缓存维护前的退休状态采集合并

fwb_capture_retirement 读取当前已停止 VMCS 的 RFLAGS、interruptibility、pending debug、DR7、入口事件和 IDT-vectoring 字段，仅在整组读取和验证成功后发布 flags/blocking。读取失败不改写输出；无效 vectoring 的低位载荷不当作有效事件，字段高位非法或 valid 位存在则拒绝。该入口不证明指令、CPL 或缓存域所有权，调用者继续负责这些条件。

正式 BSP/AP 严格路径共用采集入口，删除重复读取与检查。Windows BSP 的 ordering-only 路径也先采集，再使用共享 vmx_retire 提交；原总分发入口的 RF/遮蔽准入限制未放宽。原来已验证的 NMI 遮蔽按原始 VMCS 值保留。

测试新增六次读取逐次失败、输出不变、缺失回调、非法 flags/遮蔽/debug/DR7/事件/vectoring 和无效 vectoring 载荷允许；既有严格退休、nested 缓存和安装/注册测试通过。三种 M2 构建通过，完整宿主回归正在运行。L2 的事件恢复契约仍与严格入口不同，本轮没有直接套用该采集器；真实 Guest 和缓存维护未执行。

完整宿主回归随后退出码 0，日志 `/tmp/syle-hv-cache-capture-20261202g-full.log`，包含共享退休顺序、严格缓存退休和本轮状态采集的验证。

## 独立缓存实验移出正式源码区

将 cache_uc_probe.c 与 cache_registered.c/.h 移至 hv/experiments/cache。前者为 N26 单 CPU UC 探针，后者仅由旧 nested UC/WT 实验调用；正式 M2 源集不引用它们。同步调整历史 Makefile、nested_guest 的条件包含与说明，未保留旧路径转发头。公共 cache_page、lease、maintenance 等仍有其他消费者，继续保留；正式 firmware_cache_kvm_native 也未移动。

按历史 Makefile 编译两个实验对象及 N27–N30 四种 adapter 配置，均通过。编译同时暴露并修复旧 UC 探针缺少显式 boot.h 和 UC/WT 配置下 sparse_fills 仅写未读的告警；没有改变实验执行逻辑。日志 /tmp/syle-cache-experiments-build.log。本轮未执行真实 Guest 或完整宿主回归，目录迁移不构成缓存一致性验证。

## 旧 OVMF cache observer 归入缓存实验目录

firmware_ovmf_cache_kvm_observe.c 仅由非默认 firmware-ovmf-cache-kvm.mk 引用，迁至 hv/experiments/cache 并同步其显式源路径和相对包含。保留 SYLE_CACHE_KVM_FIXTURE 编译保护及原有限制；共享 firmware_cache_kvm_native.c 继续留在正式源码区。静态清单同步本轮及前轮缓存实验的新路径。

迁移前后均用历史 Make 目标编译 observer 对象通过，日志为 /tmp/syle-cache-observer-before.log 和 /tmp/syle-cache-observer-after.log。迁移后首次构建被自动生成 .d 中的旧源文件路径阻断，删除该目标的过期依赖文件后成功重编译；README 记录此增量构建处理。只改变目录与包含路径，未验证完整历史镜像链接或真实 Guest。

## 基础/APIC/时钟/IRQ OVMF 观察入口归档

四个阶段性 observer 移至 hv/experiments/ovmf，保持原实验逻辑和相对公共依赖。引用核对包含不带 .c 的模块列表：APIC 与时钟原先通过 FA_MODS/FC_MODS 加通配规则选源，现在新增显式对象规则，基础观察和 IRQ 更新现有显式规则。quiet/cache 等链接配方继续使用相同对象名，不改变其排除和复用关系。正式 M2 源集不引用这些入口。

迁移前后四个对象均按历史 Make 配置编译通过，日志 /tmp/syle-observers-before.log 与 /tmp/syle-observers-after.log。迁移时清理对应四个自动生成 .d 文件，避免过期路径阻止重编译。更新目录说明与静态清单；未验证完整历史镜像链接、真实固件启动或中断注入。正式共享能力仍需继续合并语义，归档运行器本身不完成设备实现重构。

## HPET 指令提交复用 VMX 退休顺序

正式 HPET 原生与 nested 访问回调改用 arch/x86/vmx/retire.h，删除重复 RF/遮蔽/RIP 写入。继续使用设备访问 guard，RSP 目的寄存器先写，其他 GPR 和设备状态在提交成功后发布；nested 仍在退休后处理重入事件。原生入口仅接受无单指令遮蔽的状态，不扩大准入。

HPET 提交测试连接共享 helper，覆盖原生/nested、读写、RSP/普通寄存器、RF 有无及各写入失败/重入；nested 输入采用有效的 IF+STI+NMI 组合，确认 STI 清除而 NMI 保留。HPET 寄存器与交付测试均通过。默认、Windows 并行 nested、runtime 并行 nested 三种构建通过，日志 /tmp/syle-hpet-retire-20261202-{default,win,runtime}.log。本轮未执行完整宿主回归或真实 Guest；平台 IRQ 配置分支和其他退出路径仍待统一。

## HPET 提交状态由调用上下文提供

原生与 nested HPET 指令上下文显式携带 hpet_access_guard；VMCS 写回、共享退休和事件完成后的失败检查不再从全局 firmware_vm 查找 guard。装配入口绑定所属 VM 的设备 guard，设备事务仍负责忙状态和失败锁存。底层 VMCS 选择仍由运行器负责，此项不表示实际后端已经支持多 VM。

提交测试新增独立设备/guard，在原全局 guard 已失败时执行原生和 nested 读提交，覆盖 RSP 与普通寄存器并确认各 guard 不串用；既有逐写失败、重入和设备暂存测试通过。默认、Windows 并行 nested、runtime 并行 nested 三种构建通过，日志 /tmp/syle-hpet-context-20261202-{default,win,runtime}.log。完整宿主回归正在运行，未执行真实 Guest。

完整宿主回归随后退出码 0，日志 /tmp/syle-hpet-context-20261202-full.log，包含 HPET 共享退休与显式 guard 上下文测试。

## HPET 访问与轮询显式选择 VM

firmware_hpet_access 和 firmware_hpet_tick 接收 VM 指针，设备、访问/交付 guard、采样 epoch 与参考时间从同一 VM 读取。原生 MMIO、nested MMIO 和周期轮询装配处显式传入当前 VM，避免访问函数自行选择全局状态。宿主时钟源与 IRQ pulse 的平台路由仍由单 VM 运行器提供，尚未宣称端到端多 VM。

新增 hpet_owner 测试提取正式访问/轮询实现，在基础和 IRQ 配置下验证两份 VM 的设备、guard 和时间 epoch 不串用：一个失败或时钟不匹配不会阻止另一个合法访问。测试加入统一宿主入口。新测试及已有 HPET 提交/交付测试通过，三个 M2 配置构建通过（/tmp/syle-hpet-owner-20261202-{default,win,runtime}.log），脚本语法及 diff 检查通过。本轮未重复完整宿主回归或真实 Guest。

## HPET IRQ 路由使用显式上下文并在重入失败后停止

firmware_hpet_route 显式携带 IOAPIC、PIC 和 hpet_delivery。pulse 不再通过 win_irq_line 隐式选择全局 IOAPIC，而由 tick 绑定传入 VM 的控制器和交付状态；旧 PIC 仍由运行器 disk_legacy 提供，尚未完成其状态迁移。

同时修复交付回调的失败边界：每次 IOAPIC 置位/撤位后检查 delivery 的 failed/busy，再决定是否执行下一阶段，PIC pulse 后也检查。原来递归投递已锁存失败时仍会继续三个路由调用，现在在当前阶段停止；已发出的边沿不回滚，pending 与失败锁存保留，禁止重放。

正式 pulse 提取测试覆盖每阶段普通失败及递归进入，确认调用数等于故障阶段且之后不重放；HPET 归属和提交测试通过。默认、Windows 并行 nested、runtime 并行 nested 三种构建通过（/tmp/syle-hpet-route-20261202-{default,win,runtime}.log）。未重跑完整宿主回归或真实中断交付。

## 旧式 PIC/PIT/UART 域归入 VM

正式运行器的 disk_legacy 与 disk_legacy_ready 全局状态移至 VM.devices.legacy/legacy_ready。同步原生/AP/nested 周边路由、管理输入、块设备 IRQ、性能诊断及初始化引用；管理快照增加域就绪标志，重建路径清零同一 VM 的域。HPET tick 现在绑定所选 VM 的 PIC，与其 IOAPIC 和交付状态一致。历史 quiet 实验保留自己的旧状态。

域地址保持稳定，lpd_init 以成员地址建立 domain ID，原有 lpd_bind 在事务发布后重绑 UART 回调的规则不变。新增测试使用真实 firmware_vm 对象和 lpd 实现，验证两 VM 的 UART/PIC 归属、一个域失败不影响另一个、重建不串改回调或接收状态；HPET 归属/交付、运行优先级和安装/注册测试通过。三种 M2 构建通过（/tmp/syle-legacy-owner-20261202-{default,win,runtime}.log），完整宿主回归正在运行。PIC 注入运行状态、PIT2 及部分适配仍是运行器全局量；不据此宣称多 VM 执行或真实硬件验证完成。

完整宿主回归随后退出码 0，日志 /tmp/syle-legacy-owner-20261202-full.log，包含本轮旧式设备域隔离及最近 HPET 路由失败边界测试。

## PIT2 状态与时间准入归属 VM

PIT2 与首次初始化标志从运行器全局量移至 VM.devices.pit2/pit2_ready。BSP/AP 的共用访问适配显式接收 VM，从其参考时间与原点计算 PIT tick；管理快照覆盖设备及就绪标志，重建路径清零二者。保持原 mode0、低/高字节访问和端口限制，没有扩大 8254 能力。

新增测试提取正式适配并使用真实 VM 对象及 PIT2 模型，验证两 VM 的时间/端口状态独立、VMCS 写入失败只锁存所属设备、失败后禁止写回、单独重建和反向时间拒绝。测试、既有 PIT2 语义和安装/注册测试通过；默认、Windows 并行 nested、runtime 并行 nested 构建通过，日志 /tmp/syle-pit2-owner-20261202-{default,win,runtime}.log。新测试加入统一入口，本轮未重跑完整宿主回归或真实 Guest。

## PIC 注入记录归入 BSP 执行对象

原 disk_pic_run、disk_pic_active、disk_pic_window 迁至 firmware_vcpu_execution.legacy_pic，分别表示注入运行记录、LINT0 ExtINT 接管状态和 VMCS 中断窗口。正式平台绑定 BSP，AP 访问共享 PIC 寄存器但不接管 BSP 的注入 ticket；AP 准入继续检查 BSP 是否仍有在途注入。PIC 寄存器继续归 VM.devices.legacy，执行状态与设备状态明确分离。

同步初始化、管理清理、调度准入、异常互斥及诊断引用。管理快照由只记录 lpr_runtime 改为记录整个 legacy_pic，包含 active/window。非 disk 配置原先使用的 false 宏移除，对应未启用执行对象保持零初始化。历史 quiet 实验未改。

安装/注册及运行优先级测试通过；PIC04 组合测试与其 freestanding 检查通过，日志 /tmp/syle-pic-execution-integration.log。默认、Windows 并行 nested、runtime 并行 nested 构建通过（/tmp/syle-pic-execution-20261202-{default,win,runtime}.log）。未重复完整宿主回归或真实 PIC/VMCS 运行。

## BSP #GP 注入状态归入执行对象

将正式运行器 disk_gp 迁至 bsp.gp，保存 pending/failed/busy、注入计数及严格固件路径的 RIP/CR3 历史。异常注入、进入检查、退出确认、nested L1 MSR 路径、管理快照与重建清零统一引用对应 BSP 执行对象；历史 quiet 实验保持原样。该状态绑定 VMCS 生命周期，不属于虚拟磁盘或 VM 共享设备。

既有 #GP gate/handler/frame、重复 RIP、退出凭据、部分 VMCS 写入测试和安装/注册测试通过。默认、Windows 并行 nested、runtime 并行 nested 三种构建通过（/tmp/syle-gp-owner-20261202-{default,win,runtime}.log）。未重跑完整宿主套件或真实异常注入。Windows 与 nested L1 的直接提交路径仍不同于严格 fbg_inject 的重入/失败保护，需继续统一；本轮仅改变状态归属。

## #GP 注入共用受保护的 VMCS 提交

新增 fbg_stage，负责已准入 #GP(0) 的 RF/error/length/event 写入，事件 valid 最后发布，不推进 RIP。它持有 fbg_state 的 busy，回调重入锁存 failed；每次写入后检查失败和 busy，任一部分写入失败禁止后续提交与重放，只有全部成功才设置 pending。调用者仍证明 flags、实际退出、空闲事件及交付条件；helper 不替代严格指令/IDT/栈准入。

严格 fbg_inject、Windows MSR #GP 与 nested L1 MSR #GP 共用该入口。严格路径保留原读回校验回调与 RIP/CR3 历史；另外两条沿用普通 VMCS 写回调。nested L1 原本先写错误码/长度，现在与其他路径一样先写 RF，仍以有效事件最后提交。修复其部分写入失败未锁存 gp.failed 以及缺少同步重入保护的问题。

新增四个提交阶段的失败与递归进入测试，确认失败后无后续写入/重放，pending 仅在完整成功后发布，普通提交不修改严格历史计数。既有 #GP 及安装/注册测试通过；三种 M2 构建通过（/tmp/syle-gp-stage-20261202-{default,win,runtime}.log）。异常退出后的完成/清除仍存在配置差异，未重跑完整宿主回归或真实 Guest。

## #GP 完成清除共用失败边界

新增 fbg_complete，接收调用者已验证的交付完成条件，依次清除 entry event、error 和 length。只有完整成功才释放 pending；任一写失败或回调重入锁存 failed，保留 pending，停止后续写入与重放。严格 fbg_after 保留退出 reason/vectoring/interruption 准入，Windows disk_gp_after 保留 proven 和 vectoring/interruption 检查，两者共用清除实现。调试 #PF 分支没有混入 #GP 状态。

新增三个清除阶段的普通失败和递归测试，检查 pending 保留、后续写入停止、重复清除拒绝及严格历史计数不变；既有 #GP 测试通过。三种 M2 构建通过（/tmp/syle-gp-complete-20261202-{default,win,runtime}.log），完整宿主回归正在运行。不同路径的退出准入策略仍有差异，实际 Guest 异常交付未验证。

完整宿主回归随后退出码 0，日志 /tmp/syle-gp-complete-20261202-full.log，覆盖近期 PIT2/PIC/#GP 状态迁移及共享注入/清除提交。

## 固件 PCI 串口状态归入 VM

正式 console_state 移至 VM.devices.console，涵盖合成 PCI 串口 BAR、command/probe、UART 收发与失败状态。它与 VM.devices.legacy 中的 ISA UART 是不同设备，保留各自语义。同步端口分发、PCI BAR 冲突检查、管理输入和重建清零；管理快照新增整个 console 设备，避免遗漏该状态。历史 quiet 实验及运行器输出诊断缓冲未迁移。

固件串口配置、256 字节收发、解码开关及提交原子性测试通过；安装/注册测试及三种 M2 构建通过（/tmp/syle-console-owner-20261202-{default,win,runtime}.log）。未重跑完整宿主回归或真实固件串口。输出日志缓冲和部分适配仍是运行器状态，设备状态迁移不表示串口模型已经扩展为完整 16550。

## 固件串口事务增加重入与发布保护

fcon_state 增加 busy，I/O 写回期间对同设备再次进入 I/O、receive 或 config 会锁存 failed。外层回调返回后检查失败与忙状态，失败时不发布暂存 UART、计数、GPR 或输出字节，禁止重放。busy 防同步重入，调用者仍负责串行访问。

新增 fcon_config_commit，集中 PCI 配置暂存、RIP 合法性、写回和状态/GPR 发布，正式 console_cpu_config 仅保留指令/端口解析并调用该入口。历史 quiet 适配未整体改写。

测试覆盖 I/O 与配置两类外层事务，分别在回调中重入四种入口，确认即使回调返回成功也不发布；配置写回失败、成功读写及已有 256 字节收发测试通过。测试初稿未设置 UART 的有效发送 LCR，修正测试初始化后重跑通过。安装/注册和三种 M2 构建通过（/tmp/syle-console-commit-20261202-{default,win,runtime}.log）。未重跑完整宿主回归或真实串口。

## PM/PCI 事务禁止重入后的状态发布

fpp_state 增加 busy，在 RIP 写回期间再次进入 fpp_io 会锁存 failed；外层写回返回后检查 failed/busy，避免用暂存状态覆盖回调中的失败并错误发布 PCI 配置或 RAX。提交后才发布设备状态的顺序保持不变，采样时间仍按原契约先推进且不回滚。此 guard 不替代调用者的跨 CPU 串行化。

新增 PCI 地址写入与 absent-port 读取两类重入测试，回调递归进入后仍返回成功，验证外层失败、配置/GPR 不发布、只保留外层采样时间并禁止重放。基础/完整 PM 配置、串口及两种 fw_cfg 事务测试通过；三种 M2 构建通过（/tmp/syle-pm-commit-20261202-{default,win,runtime}.log）。未重复完整宿主套件或真实设备访问。

## 微码签名状态与 POST 锁存器分别归属 vCPU/VM

BSP 的 disk_microcode 与 AP 外层 microcode 字段统一归入 firmware_vcpu_execution.microcode，MSR 适配继续显式接收所属执行对象。它只是虚拟签名刷新模型，不表示宿主微码版本或更新能力。端口 0x80 的 disk_post 归入 VM.devices.post，BSP/AP 访问同一 VM 锁存器；不执行宿主端口 I/O。

管理快照补充 BSP microcode 与 POST 状态（AP 随完整 aps 快照覆盖），重建清零同步更新。虚拟微码模型、POST 模型及分发、安装/注册测试通过；三种 M2 构建通过（/tmp/syle-cpu-post-owner-20261202-{default,win,runtime}.log）。未重跑完整宿主套件或真实 Guest，历史 quiet 实验未改。

## PCI 串口模型进入 devices 目录

firmware_console.c/.h 移为 hv/devices/pci_serial.c/.h，明确其设备职责；运行器继续保留指令解析、端口路由和输出适配。更新正式 CMake、历史 console Make 目标、VM 类型、运行器、quiet 实验与测试引用，不保留旧路径转发头。

移除模型中未使用的 PM 头文件；串口测试不再链接 PM/PCI 探针、端口92、CPU hotplug 和 PM timer，仅链接 pci_serial 与 linux_uart。该独立链接测试通过，既有安装/注册测试及历史串口模型对象编译通过。三种 M2 构建通过（/tmp/syle-pci-serial-module-20261202-{default,win,runtime}.log）。静态清单同步新路径；未重新链接完整历史镜像、重跑完整宿主回归或执行真实串口。

## 通用 VMX 标量 I/O 编码检查移至架构层

将 fpp_encoding 从 PM 实现移为 arch/x86/vmx/io_instruction.h 的 vmx_scalar_io_encoding。它仅校验受支持 IN/OUT 字节与 VMX qualification 的对应关系，不负责模式、CPL、DX、设备访问或退休。原字节/字/双字、立即端口与 DX 形式及前缀限制保持不变。正式与历史 quiet 调用点、PM 和测试总线改用架构接口，移除旧 PM 声明/实现。

fw_cfg 不再包含 PM 头；fw_cfg 两套事务测试与 RAMFB 事务测试移除 PM、PCI 探针、CPU hotplug、port92 和 PM timer 链接依赖，独立通过。PCI 字符串测试删除编码检查占位 stub，使用真实架构实现。PM 编码/事务、PCI 字符串、PCI 总线与磁盘组合测试、架构头独立 freestanding 编译及三种 M2 构建通过（/tmp/syle-vmx-io-module-20261202-{default,win,runtime}.log）。未重跑完整宿主回归或真实 I/O 退出。

## 设备边界整体验证与根目录宿主测试归置

最近串口/PM 提交保护、串口设备模块迁移和 I/O 编码架构接口变更的完整宿主回归退出码 0，日志 /tmp/syle-device-boundaries-20261202-full.log。复核 HV 非实验实现的 krnl 私有包含，仅发现根目录两项宿主审查测试引用内核测试 fixture；正式运行器没有此类引用。

将 typed_root_overlap_test.c 与 nested_atomic_dispatch_review_test.c 移至 hv/tests，调整 fixture 相对包含、N39B2 入口和静态清单。N41C 独立审查脚本此前仍从 krnl 寻找已迁移源码，现显式解析 HV/内核源归属，并覆盖 HV 头文件哈希；编译、变异源码和完整性检查使用相同定位规则。未削弱其变异必须编译并触发语义断言的要求。

迁移后的 overlap 协议测试通过，包括 86 项破坏性变异；N41C 独立审查正在运行。上述均为宿主证据，不验证真实 VMX/INVEPT。

N41C 独立审查随后退出码 0：4 个生产切片通过，25 个削弱变异全部编译后触发语义断言，310 个纳入证据的文件哈希未变。日志 /tmp/syle-n41c-relocated.log。迁移后的源码定位和测试目录均由本次实际执行验证。

## N41C 独立测试入口集中到 hv/tests

继续迁移 typed_root_atomic_entry_review_test、nested_atomic_fixture_review_test、nested_owner_atomic_review_test 三个独立入口，调整其生产头和共享 fixture 相对包含；N41C source_file 显式解析四个测试入口的新路径。typed_root_atomic_review_test 作为跨 N41B/N42A/N44/N45 的共享 fixture 暂保留，避免只移动一端造成其他入口断链。新增 hv/tests/README.md 说明统一与历史测试入口及证据边界。

使用 N41C 脚本的相同编译函数、宏、运行函数及哈希检查重新执行四个基础切片，全部通过，日志 /tmp/syle-n41c-test-directory.log。本轮仅移动测试源；25 项变异矩阵沿用前轮已通过证据，未再次执行，不把基础切片结果宣称为本轮完整独立审查。

## 删除正式运行器中无消费者的历史计数

全引用复核确认 disk_notifies、disk_completions、disk_pic_receipts、disk_irq0_receipts、disk_irq4_receipts、disk_rx_sent、disk_rx_read 七个正式计数只写不读，也未参与快照、日志或准入，因此删除其声明、递增、无用 RX 判定及重建清零。保留实际用于诊断的 disk_irq5_receipts。

PIC 退出后的 source 合法性检查保留：普通配置仅允许 0/4，persistent 另允许 5 并累加 IRQ5 计数。UART/磁盘操作、提交和管理队列计数不变，历史 quiet 实验未改。安装/注册及三种 M2 构建通过（/tmp/syle-dead-counters-20261202-{default,win,runtime}.log）；未重复完整宿主回归或真实 Guest。

## 串口输出捕获限定为历史探针能力

复核正式运行器所有 console_output/console_count 消费者，仅 console_matches 在 CONSOLE_PROBE 或 DISK_PROBE 配置中读取缓冲。将 64 KiB 捕获数组、计数和重建清零限制在相同配置内；PCI 串口与旧式 UART 输出统一调用 console_live_byte，在探针配置中先记录再输出，普通配置直接交给 fmg_emit。保留原缓冲满后从头记录及匹配条件，不改变设备状态和正常日志发送。

安装/注册测试及默认、Windows 并行 nested、runtime 并行 nested 三种 M2 构建通过，日志 /tmp/syle-console-probe-boundary-20261202-{default,win,runtime}.log。临时宿主检查提取实际输出函数，分别编译普通及两种探针配置，验证 65539 字节输出、回绕记录与捕获符号只在探针配置存在。该检查仅验证输出辅助函数，未运行完整历史探针镜像；本轮未重跑完整宿主回归或真实 Guest。

## 复位与配置探测锁存器归属 VM

将 persistent_reboot、persistent_cf9、persistent_cfb 从运行器全局量移至 VM.platform_control，分别表示请求重建、CF9 复位寄存器和 Type-1 平台 CFB 探测锁存器。BSP/AP 的复位和配置探测适配显式接收 VM，复位 flush 选择该 VM 的后端绑定；管理快照新增整个控制对象，重建清零，运行循环与管理重启分支读取所属 VM。

新增宿主测试提取正式适配并使用真实 firmware_vm 与 VMX 编码校验，验证两 VM 锁存器读写隔离、CFB 写回失败不发布、复位 flush 选取正确绑定、flush 失败不发布 reboot、单独重建不影响另一个 VM。测试及安装/注册测试通过，已加入统一宿主入口；三种 M2 构建通过，日志 /tmp/syle-platform-control-owner-20261202-{default,win,runtime}.log。本轮未重跑完整宿主套件或真实 Guest。

这一步只收敛状态归属。复位路径原有 flush/状态改变早于 RIP 提交的顺序保留，仍需建立统一的副作用提交与失败锁存协议；BOOT_PERF 的队列排空适配仍使用运行器绑定，不能据此宣称完整多 VM 复位或事务重入安全。

## 平台控制副作用与指令提交失败边界

VM.platform_control 增加 failed/busy。复位与 CFB 入口共用这一状态域：回调重入锁存 failed；失败后禁止再次执行。CF9、CFB、读入 RAX 和 reboot 均先暂存，复位请求依次完成可选队列排空、后端 flush 和 RIP 写回后才发布；每个副作用回调返回后检查 failed/busy。任何部分失败都停止后续操作并保留失败标志，已执行的外部 flush 不回滚，也不允许重放。重建才清除此状态。

扩展实际适配测试，覆盖 flush 成功而 RIP 失败时不发布复位/锁存器且禁止重复 flush、读取失败不发布 RAX、复位与 CFB 之间的双向回调重入，以及 BOOT_PERF 排空失败/重入时不继续 flush 或 RIP 写回。普通和 BOOT_PERF 两种测试、安装/注册测试及三种 M2 构建通过，日志 /tmp/syle-platform-control-commit-20261202-{default,win,runtime}.log。完整宿主回归正在运行。

busy 仅防同步重入，不代替跨 CPU 串行化。指令准入和现有 RIP 写回机制保持原范围，尚未统一 RF/中断遮蔽退休；BOOT_PERF 队列排空仍绑定正式运行器，真实 Guest 重启也尚未验证。

完整宿主回归随后退出码 0，日志 /tmp/syle-platform-control-commit-20261202-full.log，包含平台控制归属和普通/BOOT_PERF 提交失败、重入测试。该结果不替代真实 VMX/Guest 重启验证。

## 平台控制模型从运行器独立

将 firmware_platform_control 定义及 CF9/CFB/reset 字节访问、暂存、失败锁存和发布顺序移至 hv/platform/control.h。模型只依赖标准类型及排空、flush、退休回调；不包含 VM、VMCS、Guest 寄存器数组或宿主块设备类型。CFB 与复位现在共用同一事务实现，保留原允许值和端口范围。

运行器保留指令/模式准入并桥接回调，flush 从显式 VM 取后端，退休沿用 irq_write；BOOT_PERF 的排空仍使用既有运行器适配。管理对象继续持有模型状态，快照与重建规则不变。

独立模型测试验证不合法访问不产生副作用、排空/flush/退休顺序、每阶段失败及重入停止后续调用、成功后发布以及读取不触发 flush；原正式适配测试在普通/BOOT_PERF 配置下通过，安装/注册和三种 M2 构建通过，日志 /tmp/syle-platform-control-model-20261202-{default,win,runtime}.log。独立测试已加入统一宿主入口，本轮未重复完整宿主套件或真实 Guest；上一轮完整宿主回归为 /tmp/syle-platform-control-commit-20261202-full.log。

## 退休状态采集归入 VMX 架构接口

核对平台控制接入退休逻辑时发现，原 fwb_capture_retirement 除采集 RF/interruptibility 外，还要求 TF 清除、无 pending debug、DR7 为复位值、无 entry event/有效 IDT vectoring。这是现有无调试交付路径的受限准入，不能不加分析地作为全部 I/O 的通用准入。

将该实现及退休状态类型从 firmware_wbinvd 移至 arch/x86/vmx/retire.h，命名为 vmx_capture_quiet_retirement/struct vmx_retirement，显式记录限制。BSP/AP 缓存路径改用架构接口，原校验条件与失败时不发布输出的规则保持不变；删除缓存层旧声明，不增加兼容别名。平台控制本轮尚未接入该受限策略。

采集测试从缓存测试中移成独立 vmx_retirement_capture 测试，仅包含架构头并单独编译；六阶段读取失败、调试/事件准入及输出原子性覆盖保留，加入统一宿主入口。独立采集、缓存退休、HPET 提交和两种平台控制适配测试通过；三种 M2 构建通过，日志 /tmp/syle-vmx-retirement-capture-20261202-{default,win,runtime}.log。本轮未重复完整宿主回归或真实 Guest。

## 平台 I/O 退休接入共享 VMX 提交

复核发现 BSP 通用分发先拒绝 TF/RF/遮蔽和 pending debug（Windows NMI 遮蔽例外），AP 平台 I/O 没有相同上层检查。现平台适配在排空/flush 之前显式采集 quiet retirement，拒绝 TF、pending debug、非复位 DR7、entry event 和有效 vectoring；不实现隐式调试交付。正常路径通过 vmx_retire 按 RF、STI/MOV-SS 遮蔽、RIP 顺序提交，保留 NMI 遮蔽，沿用平台模型 failed/busy 防止部分提交后发布或重放。

CFB 适配增加本地 CPL0 与 DX 端口匹配检查，两个入口增加长度及 RIP 加法溢出检查。BSP 的通用上层门禁未放宽，故其 RF/遮蔽路径仍可能在到达适配前被拒绝；本轮没有声称 BSP/AP 的全部准入已一致。quiet 准入为明确的受限支持边界，非完整 Guest 调试或通用 I/O 退休实现。

实际适配测试新增两端口 RF/shadow/RIP 顺序与各阶段失败、三个写回阶段重入、读字段失败、调试/事件拒绝无 flush/写回副作用，以及 CFB DX 不匹配拒绝。普通与 BOOT_PERF 配置、独立平台模型、安装/注册及三种 M2 构建通过，日志 /tmp/syle-platform-retire-20261202-{default,win,runtime}.log。未重复完整宿主回归或真实 Guest。

## 宿主延迟块任务传递显式上下文

将 host_block_service、binding.service、syle_xhci_service 的任务签名改为 work(void*) 加 context；提交时绑定函数和上下文，继续时必须传 NULL/NULL。USB 协作任务保存上下文直到函数真正完成，yield 不改变绑定，完成后清除；拒绝运行中重入、重复提交及无任务却试图传入上下文。宿主 pending/servicing 和关闭失败保留规则不变。

正式 persistent_job 从回调上下文取得 VM，磁盘队列、失败标志及后端 flush 使用该 VM；提交点显式传入 &firmware_vm。历史 quiet 声明/调用同步新接口。尚未声称排空完全对象化：检查点/关机标志、诊断计数与 IRQ 适配仍有全局依赖，后续继续迁移。

host_block 模型测试验证挂起期间上下文不被替换；实际 USB 栈切换测试验证跨多次 yield、失败侧排空、拒绝重复提交、完成清理和不同上下文复用；virtio_rw 协作队列测试同步新签名并通过。安装/注册及三种 M2 构建通过，日志 /tmp/syle-block-task-context-20261202-{default,win,runtime}.log。完整宿主回归正在运行，未执行真实 USB/Guest。

完整宿主回归随后退出码 0，日志 /tmp/syle-block-task-context-20261202-full.log，覆盖近期平台模型/退休接入、宿主延迟任务上下文和实际 USB 协作栈测试。真实硬件运行仍未验证。

## 延迟磁盘工作状态归属 VM

将 checkpoint_pending、active、shutdown_barrier、checkpoint_failed 和失败阶段字符串从全局变量迁至 VM.devices.block_work。persistent_job 使用传入 VM 的全部工作状态和存储绑定；persistent_busy/service/drain 显式接收 VM，任务提交上下文与选取的 binding 一致。复位回调、队列破坏性转换、管理暂停/释放及运行循环同步传入所属 VM。管理快照覆盖工作状态，fresh domain 清零；创建入口在 backing pending/servicing 或 work active 时拒绝重建，避免丢失在途身份。

新增测试提取正式 service/drain/job 实现，使用两个实际 VM 对象及模拟宿主执行器，验证上下文选择、独立挂起、只推进指定 VM、服务拒绝保留 active/pending/context、关机 flush 与检查点顺序、失败阶段与失败状态不污染另一 VM。测试、平台复位适配、安装/注册及三种 M2 构建通过，日志 /tmp/syle-block-work-owner-20261202-{default,win,runtime}.log；新增测试加入统一宿主入口。本轮未重复完整宿主回归或真实 USB/Guest。

IRQ 回调和性能计数仍有运行器全局适配，测试对 IRQ 使用替身，不能证明真实多 VM 中断隔离。物理 USB 执行器仍只支持单协作任务；两 VM 模型测试验证软件归属而非多绑定并行能力。历史 quiet 状态未迁移。

## 磁盘完成 IRQ 显式选择所属 VM

persistent_irq 改为接收 VM，PIC IRQ5 更新使用该 VM 的 legacy 域；原 win_irq_line 改为 firmware_irq_line(VM,pin,asserted)，IOAPIC 选择与回调上下文均属于传入 VM。延迟任务沿自己的 VM 参数投递完成 IRQ，同步磁盘和其他既有 PS/2/UART/SCI 调用同步接口。保留现有 IOAPIC 先于 PIC 的顺序和失败返回，不引入跨控制器回滚。

新增宿主测试提取实际 IRQ 路由与 win_io_enqueue，链接真实 PIC、IOAPIC、Guest LAPIC 模型，验证两个 VM 使用不同向量时的 pending/电平隔离、撤销仅影响指定 VM、不可达目标保留本 VM IOAPIC 电平但不更新 PIC、不污染另一 VM。该测试使用单 BSP 配置；不把结果扩大为多 vCPU 仲裁或真实中断投递证据。

路由测试、延迟工作归属、运行优先级、PS/2/host_pointer 及安装/注册测试通过。首次 Windows 构建发现 runtime 中两个遗漏旧函数调用，修正后以新源码快照重建三种配置全部通过，日志 /tmp/syle-disk-irq-owner-final-20261202-{default,win,runtime}.log。本轮未重复完整宿主套件或真实 Guest，性能统计和部分设备运行器适配仍待对象化。

## 磁盘诊断耗时归属 VM 工作状态

将 perf_disk_ticks/perf_disk_max 迁入 VM.devices.block_work.ticks/max_ticks。同步 notify 与延迟任务分别累加所属 VM 的统计，性能输出保留原字段名及计量方式，perf_begin 清零对应 VM；管理快照和 fresh domain 通过整个 block_work 覆盖统计。它们是宿主 TSC 耗时诊断，不作为设备时钟或准入条件。

扩展实际延迟任务测试，验证只累加执行该任务的 VM、累计值与最大值分别更新，以及重建另一 VM 不清除本 VM 的统计。归属测试、安装/注册及三种 M2 构建通过，日志 /tmp/syle-block-stats-owner-20261202-{default,win,runtime}.log。本轮未重复完整宿主回归或真实 Guest。其他 IRQ/启动性能跟踪仍在运行器，未声称全部诊断状态已对象化。

## 磁盘绑定初始化与受检接管

disk_transport_init、persistent_init 和 persistent_store_close 改为显式接收 VM，Guest RAM 适配与后端选取一致。保留后端重启作为 retain_backing 参数，由现有平台装配决定；初始化函数不再读取全局 warm-restart 标志。初始化前拒绝 binding pending/servicing，传输层初始化失败保留已取得的后端供 VM 清理。

新增宿主 host_block_take 操作：仅将静止且有效的源绑定转交至未绑定目标，拒绝同对象、空参数、在途源/目标和已绑定目标；成功后清空源，不关闭或重新探测设备。正式早期 boot_store 接管使用该接口。boot_store 仍为 VM 创建前的一次性宿主资源，不伪装为 VM 私有状态。

宿主块测试覆盖接管准入和完整移交；新适配测试在普通/BOOT_PERF 两种配置下验证 VM 选择、保留后端重启、活动绑定拒绝、初始化/关闭失败保留及早期绑定只接管一次。测试及安装/注册通过，三种 M2 构建与完整宿主回归正在运行。宿主模型和适配替身不验证真实驱动/DMA 交接。

三种 M2 构建随后全部通过，日志 /tmp/syle-block-binding-owner-20261202-{default,win,runtime}.log。完整宿主回归退出码 0，日志 /tmp/syle-block-binding-owner-20261202-full.log，覆盖最近磁盘任务状态、IRQ 路由、耗时归属及绑定接管；真实硬件交接未验证。

## virtio 延迟工作流程独立为设备模块

新增 devices/virtio_blk/work.h/.c，持有工作状态类型并实现 busy、宿主任务提交/继续、单次检查点/关机屏障/队列服务流程。状态仍由 VM 持有，模块不包含 VM/运行器类型；通过 checkpoint、IRQ、clock、shutdown-flushed 回调连接宿主和平台。管理片段只装配回调和 VM 资源，排空循环保留生命周期调用位置。回调与引用必须跨协作挂起保持有效，不允许回调重置工作对象。

HV M2 源集编译新模块。实际工作归属测试由提取任务实现改为链接 work.c 并提取薄适配，保留两 VM 隔离、挂起/拒绝/排空和统计检查；补充检查点失败与磁盘失败分离、队列失败不调用 IRQ、IRQ 失败记录所属设备。测试、绑定归属及安装/注册通过，work.c 独立 freestanding 编译通过；三种 M2 构建通过，日志 /tmp/syle-virtio-work-module-20261202-{default,win,runtime}.log。本轮未重复完整宿主回归或真实硬件。

## 同步磁盘 I/O 适配显式选取 VM

disk_port 与 disk_cpu_io 增加 VM 参数，端口解码、PCI 地址、串口 BAR 冲突、队列排空、传输暂存、统计、失败锁存/RAM abort 和完成 IRQ 均选取同一 VM。BSP/AP 分发同步传参。设备协议、BAR 范围及提交先后顺序保持原样，未将运行器的指令读取/观察/VMCS 写回一起抽象为通用执行器。

新增测试提取正式适配并链接真实 virtio rw transport/backend，验证两 VM 的不同 BAR、各自串口冲突范围、PCI 配置选择、指定 VM 的破坏性队列排空、IRQ 上下文，以及 RIP 写回失败只终止所属磁盘/RAM 适配且不发布暂存 BAR。写回与 RAM abort 使用宿主替身，测试不证明真实 DMA 或硬件提交。

新测试、工作归属、真实 IRQ 模型及安装/注册测试通过；三种 M2 构建通过，日志 /tmp/syle-disk-io-owner-20261202-{default,win,runtime}.log。新测试加入统一宿主入口，本轮未重复完整宿主回归或真实 Guest。同步 I/O 的通用退休和回调重入处理仍需继续完善。

## 同步磁盘 I/O 独立提交 guard

新增 devices/virtio_blk/access.h 的 firmware_block_access，由 VM.devices.disk_access 持有并纳入快照/重建。guard 与暂存 transport 分离，避免回调中的失败被整份设备赋值覆盖。纯指令/BAR 准入通过后进入 busy；排空、两次 Guest 队列头预检、传输和 RIP 提交之后检查 guard 与原设备失败状态，IRQ 回调后也检查再发布 GPR。同步重入锁存 failed，后续访问不再执行。

传输/RIP 失败沿用磁盘/backend 失败和 RAM abort；排空或预检失败保留资源与失败 guard，不在可能仍有宿主任务时擅自清除身份。IRQ 失败发生在既有设备发布之后，不回滚已提交设备/RIP，锁存失败且不发布读取 GPR。busy 不代替跨 CPU 串行化，传输内部回调仍遵循现有无重入契约。

扩展实际适配加真实 transport 测试，在排空、预检读取、传输、RIP 写回和 IRQ 五处触发重入并让外层回调返回成功，验证停止后续阶段、暂存 BAR 不覆盖失败、读取 GPR 不发布、失败不重放、排空保留资源及另一个 VM 不受影响。测试与安装/注册通过，三种 M2 构建和完整宿主回归正在运行。

三种 M2 构建全部通过，日志 /tmp/syle-disk-access-guard-20261202-{default,win,runtime}.log；完整宿主回归退出码 0，日志 /tmp/syle-disk-access-guard-20261202-full.log。覆盖独立工作模块和同步磁盘 guard 的新增测试，仍无真实 VMX/USB 运行证据。

## 同步磁盘 I/O 共用退休状态与提交

disk_cpu_io 在纯指令/BAR 准入后、排空和传输副作用之前调用 vmx_capture_quiet_retirement；这一适配不实现 Guest 调试陷阱交付，因此明确拒绝 TF、pending debug、非复位 DR7、entry event 和有效 vectoring。增加长度/RIP 加法溢出检查。原只写 RIP 的位置改为 vmx_retire，使用所属 VM 的 disk_access guard，按 RF、STI/MOV-SS 遮蔽、RIP 写回并保留 NMI 遮蔽；任一部分失败继续进入既有失败/abort 路径，禁止暂存发布及重放。

BSP 上层原有更严格门禁仍存在，不据适配能力声称完整 BSP/AP 准入已统一。该变化没有实现一般调试支持、所有代码段模式或硬件指令退休。

扩展实际适配测试，在 PCI 读/写两种事务中覆盖三个退休阶段普通失败和重入、顺序与 NMI 位保留；验证所有采集字段读取失败和六类不支持状态均先于排空/传输拒绝，RIP 溢出在读取指令前拒绝。磁盘适配、缓存退休、独立采集和安装/注册测试通过。三种 M2 构建正在运行，本轮未重复完整宿主回归或真实 Guest。

三种 M2 构建全部通过，日志 /tmp/syle-disk-io-retire-20261202-{default,win,runtime}.log。

## BSP 已覆盖设备先进入独立退休适配

增加 dispatch_retiring_io，在原 BSP 通用 RF/遮蔽门禁之前处理 CFB、CF9、键盘复位、磁盘 BAR 和选中的磁盘 PCI 配置访问。它仍位于退出 vectoring、CPL、基本字段读取之后；实际指令/事件/debug 准入由已实现 quiet capture 与 guard 的设备适配负责。删除旧后段重复分支，避免同一访问走两套准入。Windows 普通键盘读/命令留给 PS/2，其余设备继续使用旧门禁。

此前 BSP 对这些访问会因 RF/STI/MOV-SS 遮蔽在进入设备适配前拒绝，现可进入与 AP 共用的退休实现；并未取消上游 CPL/vectoring 检查或扩大其他设备支持。特殊调试状态仍由 quiet 策略拒绝，历史非 Windows 0x64 路由保留。

新增提取实际分发函数的普通/Windows 测试，验证精确端口和 PCI function 归属、普通键盘及其他设备回退、设备拒绝不回退、长度截断/溢出在调用适配前拒绝。分发、真实磁盘适配、平台适配、安装/注册和运行优先级测试通过；三种 M2 构建通过，日志 /tmp/syle-retiring-io-dispatch-20261202-{default,win,runtime}.log。本轮未重复完整宿主回归或真实 Guest；分发测试使用处理器替身，不声称执行完整 VM-exit。

## #GP 共享提交与固件准入策略分层

将 fbg_stage/fbg_complete 移至 vcpu/gp_event.c/.h，只依赖标准类型与 VMCS 写回调。core/firmware_vcpu.h 改为包含事件头，不再经 firmware_boot_gp.h 导入固件内存接口。firmware_boot_gp 继续保留特定 RDMSR、IDT/GDT/栈检查、重复 RIP 历史和退出 reason 准入；通用事件提交不执行这些策略。

状态布局与调用符号保留，fbg_state 中历史字段仍由严格适配使用，事件函数不读取或修改它们；因此本轮只完成代码/依赖分层，历史状态组成尚未完全分离。正式 M2 源集、历史 disk Make 链接与 snapshot 文件列表同步新模块，源局部 BOOT_LINUX 定义仍只用于严格适配。

提交/完成的失败及重入测试迁为 hv/tests/gp_event，仅链接独立事件模块；原固件策略测试入口继续运行两组测试，保留完整覆盖。独立与严格测试、freestanding 编译、相关磁盘/平台适配和安装/注册测试通过；三种 M2 构建通过，日志 /tmp/syle-gp-event-module-20261202-{default,win,runtime}.log。本轮未重跑完整宿主回归、完整历史镜像或真实异常交付。

## #GP 通用事件状态与历史策略状态分离

通用模块改用 vcpu_gp_event，只包含 pending/failed/busy；提交/清除接口命名为 vcpu_gp_stage/vcpu_gp_complete。严格固件策略的 RIP/CR3/count 独立为 runtime/firmware_gp_history.h 中的 fbg_history，fbg_inject 显式接收事件和历史两个对象。历史只在全部注入写回成功后追加，完成清除只操作事件对象。

正式 firmware_vcpu_execution 分别持有 gp/gp_history；管理快照、重建清零和诊断更新，AP 随原完整执行对象快照覆盖。历史 quiet 适配同步两个对象和新签名，snapshot 文件列表包含历史头。八项容量与重复 RIP/CR3 准入没有扩大，策略仍为明确的旧固件约束。

独立事件测试、严格策略测试及安装/注册通过；新增检查验证完成不清历史、部分注入失败不追加、相同 RIP 在另一策略域独立、缺失/满历史在写回前拒绝。三种 M2 构建通过，日志 /tmp/syle-gp-history-split-20261202-{default,win,runtime}.log。完整宿主回归正在运行，未执行完整历史镜像或真实异常交付。

完整宿主回归随后退出码 0，日志 /tmp/syle-gp-history-split-20261202-full.log，覆盖近期独立退休分发、#GP 模块与状态分层。真实 VMX 异常交付仍未验证。

## #GP 旧策略审查与 runtime 归置

把根目录 firmware_boot_gp.c/.h 移至 runtime/firmware_gp_policy.c/.h，保留所有现有准入与失败行为。正式源码集、BOOT_LINUX 源局部定义、历史 quiet 包含、disk Make 对象、snapshot 文件列表及测试引用同步新位置，不保留转发头。通用机制仍在 vcpu/gp_event，避免把严格固件检查当成所有 Guest 的异常实现。

本轮逐项核对当前源文件、firmware_disk_observe.inc 调用条件及 docs/msr-gp-model.md。后者描述的是 linux_msr_gp 候选，不足以证明当前固件实现与其源码同源；只能作为同类受限验证策略的历史证据。

| 当前限制 | 当前代码中的用途 | 后续处理边界 |
|---|---|---|
| reason31、RCX 低32位为 0xce、长度2 | 非 Windows BSP 的特定 RDMSR 分支进入严格策略；Windows 同一地址直接进入共享提交 | 需要统一虚拟 MSR 能力与未支持访问处置，不能继续由 Guest OS 宏决定异常算法 |
| 最多8项、重复 RIP/CR3 拒绝 | 只由 fbg_inject 查询 gp_history；共享提交/清除从不访问历史 | 属于该策略的有界执行限制；移除前需有统一运行预算和重复异常诊断，不能把它留在通用事件状态 |
| 指令、IDT13、GDT描述符、handler 和48字节栈预检 | 把候选限制为能由现有 owned-memory 验证的固定异常入口，拒绝更一般场景 | 与“设置 VM-entry 事件”分开；替代需要完整处理事件交付异常和向量化退出，不能仅删除预检后宣称通用支持 |
| fbg_after 的退出 reason 白名单 | 未认可的后续退出保留 pending 并停止；Windows 完成分支采用不同判定 | 应由一致的进入结果、vectoring 和事件交付状态协议替代，不能单纯放宽 reason 列表 |
| pending/failed/busy 与部分写失败禁止重放 | Windows、严格固件与 nested L1 路径共享的提交保护 | 继续作为机制保留，独立于历史策略 |

因此当前目标不是直接删除全部 GP 检查，而是替换 Guest OS 分支和受限交付模型，同时保留事件所有权、提交失败和资源隔离约束。本轮只完成证据归类与目录边界，没有声称通用异常交付已经实现。

独立事件、严格策略及安装/注册测试通过，包含 freestanding 编译；三种 M2 构建正在运行。完整历史镜像、完整宿主套件及真实异常交付本轮未执行。

三种 M2 构建随后全部通过，日志 /tmp/syle-gp-policy-runtime-20261202-{default,win,runtime}.log。

## #GP 完成清除显式接收退出凭据

vcpu_gp_complete 增加 proven、vectoring、interruption 参数，公共层在任何 VMCS 清除前检查 pending/failed/busy、回调及事件有效位。调用者仍负责证明真实进入、退出字段读取和宿主恢复；公共接口不从一个布尔值推导硬件交付。缺少凭据或仍有有效事件时保留 pending、拒绝写回；重入与非法事件所有权仍锁存失败。

Windows 正式适配移除重复的完成检查，直接传入凭据和两个字段；无 pending 的错误调用现在与公共接口一致锁存失败。严格固件策略保留 reason 白名单，公共检查拒绝后继续沿用其原有失败锁存语义。debug #PF 支路不在本次修改范围内。此步骤统一检查机制，尚未替换 OS 分支或实现 vectoring 重交付。

独立事件测试增加缺少凭据、vectoring/interruption 有效位、无效字段残留位以及缺少凭据时重入的覆盖；既有部分清除失败、逐阶段重入、pending 保留与禁止重放测试继续通过。严格固件策略测试和两模块 freestanding 编译通过。三种 M2 构建正在运行；本轮未执行完整宿主回归或真实异常交付。

三种 M2 构建随后全部通过，日志 /tmp/syle-gp-completion-20261202-{default,win,runtime}.log。

## 通用故障注入适配取代 windows_msr_gp

原 windows_msr_gp 已被 MSR、XSETBV 和 RDPMC 多种故障使用。改为 firmware_inject_gp，显式接收 firmware_vcpu_execution，不再内部读取全局 BSP 状态。Windows 配置的原调用点和 nested L1 未支持 MSR 路径共用此适配；nested 的启用、legacy PIC active、IRQ session 和 halted 限制继续在调用点表达。

共同适配在读取 entry event 前检查事件对象及 PIC inflight/IRQ window 占用，随后委托 vcpu_gp_stage 提交。nested 路径因此补齐 IRQ window armed 和 legacy PIC window 排斥，防止不同注入来源竞争；busy 重入在读取 VMCS 之前锁存失败。VMCS 访问仍由运行器的 rd/pic_write 选择当前上下文，调用者须保证选中该 vCPU 的静止 VMCS，尚非跨 CPU 通用执行接口。严格固件 GP 策略与 debug PF 支路未扩大能力。

新增 gp_admission 测试提取实际适配，使用真实 vCPU 类型及共享 GP 提交实现，验证两个执行对象隔离、各事件占用拒绝、VMREAD 失败、四阶段提交失败与禁止重放。测试和既有事件/固件策略测试通过，新测试加入统一宿主入口。三种 M2 构建及完整宿主回归正在运行；真实 VMX 异常交付未验证。

三种 M2 构建全部通过，日志 /tmp/syle-gp-admission-20261202-{default,win,runtime}.log；完整宿主回归退出码 0，日志 /tmp/syle-gp-admission-20261202-full.log，覆盖共享完成检查及本轮注入适配合并。

## 异常适配从磁盘观察片段分离

将正式 firmware_disk_observe.inc 中完整 GP/调试 PF 适配段移至 runtime/firmware_exception.inc，由运行器在磁盘装配之后独立包含。函数名改为 firmware_exception_pending/info/entry/after 和 firmware_inject_strict_gp，去除磁盘命名。待处理查询、进入检查、完成清除及严格策略注入显式接收 VM，选择其 BSP 事件、历史、内存和共享 PIC 资源；运行循环使用传入的 vm，尚未对象化的退出分发仍显式传入全局单 VM。

该片段仍依赖运行器选择的 VMCS、IRQ 身份检查与 debug PF instrumentation，不能视为独立链接的通用异常执行器。历史 quiet 实现保持原样；本轮不扩大准入或修改异常交付算法。

新增 exception_owner 测试提取实际运行器函数，在普通与 Windows 配置下检查两个 VM 的 pending/完成隔离、进入事件占用排斥、VMREAD 失败和部分清除失败；严格退出策略用替身隔离，策略本身由既有 firmware_boot_gp 测试负责。新测试加入统一宿主入口，测试及原注入适配、磁盘 I/O、块绑定测试通过。三种 M2 构建待验证。

三种 M2 构建全部通过，日志 /tmp/syle-exception-owner-20261202-{default,win,runtime}.log；既有严格 GP 策略测试及 freestanding 编译再次通过。本轮未重复完整宿主套件或真实 Guest，上一轮完整宿主回归结果不包含本次移动和 VM 参数变更。

## 调试 PF 记录归 vCPU 执行对象

移除运行器全局 debug_pf[FW_CPU_CAPACITY]，以 runtime/firmware_debug_pf.h 定义的 firmware_debug_pf 作为每个 firmware_vcpu_execution 的 debug_pf 字段。调试拦截控制和退出注入适配显式接收执行对象；BSP/AP 的 armed、pending、error、CR2 更新选择同一对象，CPU id 仅保留给暂停日志。BSP 异常查询、事件 info、进入及完成检查使用传入 VM 的 BSP 状态。

BSP debug_pf 纳入管理哈希，完整 BSP 清零覆盖该状态；AP 的既有完整对象哈希、释放清零及启动初始化覆盖对应字段。删除跨所有 CPU 的全局清零循环。暂停期间的 pf_stop 日志视图仍为运行器同步诊断资源，VMCS 访问仍要求调用方选中正确的静止上下文；本轮不改变调试 PF 注入失败或重交付规则。

exception_owner 测试增加 SYLE_DEBUG_L1_PF 配置，检查两个 VM 的 PF pending/info 选择、错误码校验、无凭据不清除及成功完成只清除所属 pending。普通、Windows、调试三组适配测试与 GP 注入/策略测试通过。默认、Windows、runtime 和 Windows kernel-debug 四种构建正在运行；本轮未执行完整宿主套件或真实调试暂停/恢复。

四种构建全部通过，日志 /tmp/syle-debug-pf-owner-20261202-{default,win,runtime,debug}.log；其中 debug 配置实际启用 Windows kernel-debug 的 PF 分支。

## BSP/AP 调试 PF 完成清除统一

发现 AP collect.debug_pf 在 VMREAD 或任一清除写入失败时也无条件清除 pending。新增 firmware_debug_pf_complete，BSP/AP 共用已有两字段清除顺序；仅全部成功后释放 pending。状态增加 failed/busy，部分写失败或同步重入保留 pending 并锁存 failed，拒绝重放。缺少进入/恢复凭据或有效 vectoring 时不写回；AP 读取失败也保留 pending。控制更新与 BSP 进入检查拒绝 failed/busy，AP 通过控制更新门禁停止再次进入。

本次仅统一现有 PF 收据完成行为，不扩展向量化重交付，也未实现调试注入/拦截控制的完整事务保护。运行器仍需保证选中对应 VMCS 和串行调用；busy 不代替跨 CPU 同步。

独立完成测试覆盖两阶段写失败、两阶段同步重入、pending 保留、无凭据/有效 vectoring/异常高位拒绝及无效字段残留位；实际 BSP 适配测试增加部分写失败、后续进入拒绝与禁止重放。测试通过，新独立测试加入统一宿主入口。四种构建和完整宿主回归正在运行。

四种构建全部通过，日志 /tmp/syle-debug-pf-completion-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-debug-pf-completion-20261202-full.log，覆盖近期异常适配拆分、调试 PF 状态归属及本轮完成保护；未执行真实 VMX 调试暂停/恢复。AP 普通 gp_pending 的收据完成仍有类似无条件清除路径，需在其注入协议审查后继续统一。

## AP 普通 GP 接入共享事件机制

移除 firmware_ap_cpu.gp_pending，AP MSR 故障改用 execution.gp 与 vcpu_gp_stage，采用共享 RF/error/length/valid-event 提交顺序。原 AP 路径在清除失败后仍无条件释放 pending；现在完成适配读取并校验 vectoring/interruption，再调用 vcpu_gp_complete，三字段全部清除成功才释放状态。缺失退出字段或尚有有效事件时保留 pending；部分写失败锁存 failed 并禁止重放。

AP prepare 显式重置输出向量，拒绝 failed/busy，pending GP 时不调用 LAPIC 注入；宿主并行 nested 快速执行门禁同步检查 execution.gp 的 pending/failed/busy。初始化清零共享 GP 状态，管理快照仍随完整 AP 对象覆盖。有效 interruption 的拒绝沿用 BSP 共享机制的能力边界，并未实现异常碰撞或向量化重交付。

新增 ap_gp_event 测试提取正式 AP 注入、完成和准备阶段的事件准入前段，链接共享事件模块；覆盖四阶段注入失败、三阶段清除失败、BSP/AP 状态隔离、读取/有效位/高位失败保留 pending、模式/交接限制，以及 pending 排斥 LAPIC、failed/busy 拒绝进入。测试与共享事件测试通过，新测试加入统一宿主入口。四种 M2 构建正在运行，本轮未重复完整宿主回归或真实 AP VM-entry。

四种 M2 构建全部通过，日志 /tmp/syle-ap-gp-event-20261202-{default,win,runtime,debug}.log；运行优先级、普通/Windows/调试异常适配及 GP 准入测试通过。

## 调试 PF 注入的部分失败保护

新增 firmware_debug_pf_stage，统一执行 RF、error、length、valid-event 四阶段写回，使用所属 vCPU 的 failed/busy 收据。每次回调后检查失败与 busy；同步重入或部分失败锁存 failed，不发布新 error/pending。正式 debug_pf_exit 在成功提交后才写 native.cr2；原有故障读取、暂停调试触发条件和 VMCS 字段值保持不变。

运行器在读取退出字段前拒绝本 PF 的 pending/failed/busy 与 GP 的 pending/failed/busy，避免覆盖另一事件的所有权。该拒绝没有实现异常碰撞或双重故障机制；控制位更新和同步暂停日志仍由运行器管理，尚需独立梳理。

独立提交测试覆盖四阶段普通失败/重入、原错误码与 armed 保留、仅完整成功发布和禁止重放。新增实际 debug_pf_exit 适配测试，验证选择不同 vCPU、失败后 CR2/error 不发布、成功发布及两类事件占用排斥；暂停调试入口使用替身且不执行。新增测试加入统一宿主入口，调试事件、异常适配、AP GP 和共享 GP 测试通过。四种 M2 构建正在运行，本轮未重复完整宿主套件或真实调试运行。

四种构建全部通过，日志 /tmp/syle-debug-pf-stage-20261202-{default,win,runtime,debug}.log。

## 调试 PF 拦截控制事务独立

将 debug_pf_control 中的 PFEC mask/match 与 exception bitmap 更新移至 firmware_debug_pf_configure，运行器仅计算 wanted 并提供 VMCS 读写适配。配置函数显式接收所属 vCPU 的调试状态，保留其他异常位及 pending/error，按 mask、match、bitmap 顺序写回，全部成功后才发布 armed。

与注入和清除共用 busy/failed 所有权：读回调期间也禁止重入，部分写失败或重入锁存失败并由现有进入门禁拒绝继续。纯 VMREAD 失败没有写入，清除 busy 后允许重试。已处于目标配置时不访问 VMCS；failed/busy 优先于这一快捷路径，不能用同值更新绕过失败。配置仍要求调用者选中对应静止 VMCS，并不提供跨 CPU 锁。

新增独立控制测试覆盖启用/停用、保留 bitmap 其他位、每个阶段普通失败和同步重入、纯读取失败重试、armed 最后发布、pending/error 不变及无操作路径。测试与提交/完成、实际注入适配和三种异常适配配置测试通过，新测试加入统一宿主入口。四种 M2 构建正在运行，本轮未重复完整宿主套件或真实调试切换。

四种构建全部通过，日志 /tmp/syle-debug-pf-control-20261202-{default,win,runtime,debug}.log。

## 调试 PF 形成独立 vCPU 模块

将 runtime/firmware_debug_pf.h 内联实现拆为 vcpu/debug_pf.c/.h，类型和配置/注入/完成接口统一命名为 vcpu_debug_pf。执行对象不再通过 runtime 头文件导入调试异常机制；模块只依赖标准类型，VMCS 访问通过显式上下文和回调传入。运行器保留 wanted 策略、故障字段准入、暂停日志和当前 VMCS 适配。

HV M2 源集直接编译新模块，四组相关测试改为链接实际 debug_pf.c，不保留旧路径转发头。模块仍是调试器 PF 拦截/重注入机制，不宣称实现完整 Guest 异常或调试模型。原来的提交顺序、失败锁存、pending/armed 发布与准入规则不变。

独立控制、提交/完成、实际注入适配、普通/Windows/调试异常适配测试通过，debug_pf.c 独立 freestanding 编译通过。四种 M2 构建和完整宿主回归正在运行；本轮未执行真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-debug-pf-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-debug-pf-module-20261202-full.log，覆盖近期 AP GP 共享事件、调试 PF 注入/控制保护及本次独立模块链接。

## GP 进入字段校验共享

新增 vcpu_gp_entry，检查所属事件的 failed/busy/pending，并在 pending 时验证 VMCS entry info 为 GP(0)、error 为零、length 为零。检查期间用 busy 防止同步重入；读取失败或字段不匹配保留 pending，重入锁存 failed。不持有事件时无须读取 VMCS；调用者继续负责活动状态、中断遮蔽与平台所有权检查。

BSP 原有三字段重复检查改为调用公共函数，保留其活动/遮蔽和 PIC/IRQ 策略。AP prepare 新增相同检查，原先仅凭软件 pending 避免 LAPIC 覆盖，现在会拒绝已损坏或被覆盖的 VMCS 注入字段。VMCS 读取通过运行器异常适配传入，不依赖磁盘适配。

共享事件测试覆盖三个字段分别读取失败、不匹配、回调重入，以及无 pending 的无操作和缺失回调拒绝。实际 AP 准备测试新增 pending 对应合法 GP 与其他向量的区分；普通/Windows/调试 BSP 适配测试、严格 GP 策略测试及 freestanding 编译通过。四种 M2 构建正在运行，本轮未重复完整宿主套件或真实进入。

四种 M2 构建全部通过，日志 /tmp/syle-gp-entry-20261202-{default,win,runtime,debug}.log。

## 调试 PF 进入字段校验共享

新增 vcpu_debug_pf_entry，pending 时检查 VMCS entry info 为 PF、error 与所属 vCPU 记录一致、length 为零。读取失败或不匹配保留 pending，读取期间的同步重入锁存失败；无 pending 不读取 VMCS。BSP 使用该接口取代内联三字段检查，并拒绝同时存在 GP pending/failed/busy。AP prepare 在控制配置后调用相同接口，不再只依赖软件 pending 避开 LAPIC 注入。

共享调试模块测试覆盖三个字段分别读取失败、不匹配及同步重入；AP 准备适配测试增加调试配置，验证正确事件/错误码通过且不注入 LAPIC，错误码或向量不同拒绝。普通/Windows/调试 BSP 适配测试通过。四种 M2 构建正在运行，本轮未重复完整宿主套件或真实 VMX；尚未实现事件碰撞交付。

四种 M2 构建全部通过，日志 /tmp/syle-debug-pf-entry-20261202-{default,win,runtime,debug}.log；BSP 适配额外覆盖 GP pending/failed/busy 与 PF pending 同时存在的拒绝路径，测试通过。

## VMCS 事件字段操作合并到架构层

新增 arch/x86/vmx/event_fields.h，合并 GP 与调试 PF 注入/清除的四处字段写入循环，以及进入校验的两处字段核对循环。内部接口接收稳定的 failed/busy 地址、字段和值数组及 VMCS 回调；只负责硬件字段传输和回调重入保护，不持有事件状态、不决定向量或准入。

vcpu/gp_event 与 vcpu/debug_pf 保留 pending/error/armed 发布、GP 与 PF 各自的退出凭据限制、清除字段数量及无事件行为。调试控制配置包含读取后更新的不同流程，继续保留其独立事务。所有调用仍要求选中静止 VMCS、串行执行和有效数组/回调；此内部接口不提供跨 CPU 锁或统一事件仲裁。历史 disk snapshot 的依赖列表补入共享头。

独立 GP、PF 控制/提交/进入/完成、实际注入、BSP/AP 适配及严格固件策略测试通过，既有逐阶段失败、读取不匹配和重入覆盖直接验证共享操作。GP freestanding 编译通过。四种 M2 构建和完整宿主回归正在运行，未执行完整历史镜像或真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-event-fields-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-event-fields-20261202-full.log，覆盖近期 GP/PF 进入检查及共享 VMCS 字段操作。

## 并行 nested 寄存器快速路径统一事件门禁

核对 fmp_run_ap 与 fmp_nested_register_burst：快速路径只显式排除了 GP 收据，未覆盖调试 PF 和 LAPIC IRQ/NMI 的保留记录。新增 firmware_vcpu_events_idle，用于 AP 的寄存器快速路径准入，检查三类事件的 pending/vector、failed、busy；快速执行循环每次也复查。准入未通过时使用原普通进入路径，由协调器处理收据；循环中异常出现的非空状态拒绝继续快速重入。

这是 AP 优化路径的所有权边界，不是统一事件仲裁器；BSP 的旧 PIC 收据不属于此检查。LAPIC 已到达但尚未保留的 NMI/IRR 不属于收据，继续按原调度策略轮询，不因本函数直接阻止快速路径。现有 VMCS event/vectoring/IF 等运行时条件继续保留。

新增测试穷举八个布尔占用/失败位组合，检查保留 vector 非零拒绝、另一个 vCPU 不受影响、仅 armed/error 和未保留 NMI 不被误判。测试及运行优先级测试通过，加入统一宿主入口。四种 M2 构建正在运行；测试验证状态准入，不执行真实 nested burst。本轮未重复完整宿主套件。

四种 M2 构建全部通过，日志 /tmp/syle-event-ownership-20261202-{default,win,runtime,debug}.log。

## IRQ/NMI 提交共用 VMCS 字段保护

vcpu/event_commit 的 IRQ 注入、NMI 注入和收据清除改用 vmx_event_fields_write，删除三处重复回调/失败处理。事件向量保留、LAPIC IRR/ISR 发布、NMI 到达与保留区分、退出凭据和 vectoring 限制保持原接口语义；回调成功且 guard 完整后才发布软件状态。

原实现回调返回后先清除 busy，无法识别回调过程中丢失 busy 的情况；共享操作在结束前检查 guard，发现该情况锁存 failed，不发布 LAPIC 或保留向量变化。回调仍不允许主动重置状态，这一检查仅保证违约时失败关闭，不提供并发同步。

事件提交测试继续覆盖正常 IRQ/NMI、后到 NMI 保留、写入失败、重入与错误收据；新增三种操作分别丢失 busy 的测试，确认失败与状态保留。事件提交、运行优先级、GP 和调试 PF 测试通过。四种 M2 构建正在运行，本轮未重复完整宿主套件或真实中断交付。

四种 M2 构建全部通过，日志 /tmp/syle-irq-event-fields-20261202-{default,win,runtime,debug}.log。

## 实际进入路径校验本地事件单一所有权

新增 firmware_vcpu_local_events_valid，检查 GP、调试 PF、LAPIC IRQ/NMI 的 failed/busy 和保留向量范围，并要求 pending/vector 所有者最多一个。BSP 正常进入与两处连续进入点接入检查；AP prepare 在设备操作之前和事件准备后检查，避免既有冲突状态继续执行准备操作。快速路径的 events_idle 复用该检查，再要求无所有者。

该接口验证本地软件收据，不读取 VMCS、不仲裁事件优先级，也不实现异常碰撞。BSP 的旧 PIC inflight 包含无实际注入的预约区间，不能简单作为第四个 pending 计数，因此其现有平台检查保持独立。后续统一 PIC 需要先区分预约与已注入事件。

所有权测试穷举三类 pending 组合、各 failed/busy 标志及向量范围；实际 AP 准备测试验证 GP 与 IRQ 同时占用、IRQ 失败均在任何读取/LAPIC 操作前拒绝。普通与调试 AP 测试、事件所有权和运行优先级测试通过。四种构建与完整宿主回归正在运行，尚无真实 VMX 进入证据。

四种 M2 构建全部通过，日志 /tmp/syle-entry-owner-gate-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-entry-owner-gate-20261202-full.log，覆盖近期快速路径门禁、IRQ/NMI 共享提交及实际进入所有权校验。

## PIC 实际注入纳入进入门禁

核对 lpr_before/pmg_before/lei_stage：inflight 表示 before/after 调用周期，既可能没有 IRQ，也可能延迟窗口或让位给已待处理异常；只有 LEI_STAGED 且 armed 表示实际完成事件写入。新增 firmware_vcpu_entry_events_valid，在本地 GP/PF/LAPIC 校验基础上检查 PIC runtime/glue 失败与忙状态，并对非 IDLE 阶段要求 active、ready、inflight、STAGED/armed、无 cancellable/cleaned、非零 token 及事件/票据 serial/vector 一致。

已注入 PIC IRQ 排斥其他本地事件；IDLE 的空预约允许与待处理异常共存。DELIVERED/QUARANTINED 或未完成 stage 均不得再次进入。BSP/AP 原进入门禁改为调用扩展检查；设备端 domain/generation 与完整票据身份继续由 PIC 模型负责，未替代现有 PIC 结算协议。

新增测试链接真实 PIC、glue、runtime 和外部中断模型，覆盖空预约、待处理 GP 让位、IF 关闭窗口延迟、完整 stage、与异常/LAPIC 冲突、票据不符、未完成/已交付/隔离阶段及成功结算后再次准入。最初测试 VMCS 控制替身未提供 gw_window 要求的 bit31 导致准入失败，修正替身后通过；未更改真实控制规则。测试与 AP/本地所有权测试通过，新测试加入统一宿主入口。四种构建正在运行，本轮未重复完整宿主套件或真实 PIC 交付。

四种 M2 构建全部通过，日志 /tmp/syle-pic-event-owner-20261202-{default,win,runtime,debug}.log。

## PIC 纯设备模型归入 devices/pic

将根目录 pic_master_04.c/.h 移至 devices/pic/master.c/.h，正式设备实现单一来源，不保留转发头。该模型只包含端口寄存器、IRQ 源、掩码、预约/接受/取消等设备状态；VMCS 注入和退出收据仍由原 glue/runtime 适配负责。模型行为、pm04 接口及已有受限 IRQ/配置宏保持不变，本次不宣称已实现完整双 8259。

HV 源集及源局部编译定义同步新位置，相关宿主测试源码/脚本、设备引用和 persistent-progress snapshot 依赖列表更新。历史说明中的旧路径保留为当时记录。代码依赖检查未发现旧正式路径引用。

PIC 模型、收据桥接、实际 PIC 进入所有权和 legacy VM 隔离测试通过。四种 M2 构建与完整宿主回归正在运行，尚未执行完整历史镜像或真实 PIC 运行。

## PIC 能力从编译宏改为实例配置

恢复工作时上一轮完整回归的运行句柄及 /tmp 日志已不可用，因此未补记其退出码。代码和构建依赖仍在；本轮重新验证迁移后的代码与新增能力配置。

devices/pic/master 不再使用 SYLE_M2_WINDOWS 或 SYLE_PIC_IRQ5。sources 字段声明每个域的支持源，IRQ0/4 必须存在，IRQ3/5 可选；寄存器掩码、票据源有效性、EOI 和优先级按实例能力计算。seen3 和 pulse3 接口不再随编译宏改变布局或可用性；不支持的输入拒绝且不修改状态。pm04_init 保留 IRQ0/4 默认配置，pm04_init_sources 显式初始化能力；ICW 重初始化保留该配置。

lpd_init_sources 传递能力，正式固件装配显式选择既有 timer/UART/block 与可选 PCI serial 拓扑。历史 quiet 根据持久块设备装配选择能力，移除设备源局部 IRQ5 定义；persistent snapshot 依赖补入 domain 新接口。profile 选择仍在装配层，本次不实现任意八线 PIC 或从设备级联语义。

新增测试在同一二进制内覆盖全部来源掩码准入、四种能力的 256 个 IMR 写入、可选输入、无效初始化不修改目标、跨实例隔离和 ICW 保留配置。IRQ5 测试显式配置 IRQ3/5 并不再需要 OS 宏；磁盘 IRQ 测试显式配置实例。能力、PIC 基础/IRQ5、真实磁盘 IRQ 与 PIC 进入门禁测试通过。四种构建及完整宿主回归正在运行，未执行真实硬件或完整历史镜像。

四种 M2 构建全部通过，日志 /tmp/syle-pic-capabilities-20261202-{default,win,runtime,debug}.log。完整宿主回归确认退出码 0，日志 /tmp/syle-pic-capabilities-20261202-full.log，覆盖 PIC 目录迁移、实例能力及近期进入所有权变更。

## 串口 REP OUTSB 去除 Guest OS 编译限制

移除 disk_uart_outs 实现、BSP 串口路由与 AP 字符串 I/O 路由的 SYLE_M2_WINDOWS 条件。该实现原先已经按精确 F3 6E 编码、COM1/DX、CPL0 和长模式准入，不依赖 Windows 身份；现在各 profile 共用此受限能力。函数显式接收 VM，Guest 源内存翻译/读取、UART 操作和接收输出选择同一 VM。

每次只处理一个字节，最后一次推进 RIP，否则保留 RIP；成功提交后更新 RSI/RCX，零计数只推进 RIP。保留现有指令和地址范围限制，尚未扩展其他地址宽度、段覆盖或一般字符串 I/O；也未统一全部 RF/调试退休语义。底层设备与 RIP 提交失败继续由原 lpd_uart_io 协议处理。

新增测试提取实际适配，在普通和 Windows 两配置验证两个 VM 的目标选择、DF 两方向、零/一/多计数的 RIP 与寄存器更新，及编码/翻译/读取/提交失败不提前发布 RSI/RCX。UART 与内存操作使用替身，因此只证明适配顺序与归属。测试通过并加入统一宿主入口；四种 M2 构建正在运行，本轮未重复完整宿主套件或真实 Guest 串口运行。

四种 M2 构建全部通过，日志 /tmp/syle-uart-outs-20261202-{default,win,runtime,debug}.log；真实 legacy UART 时钟与 VM 归属测试通过。

## 旧式设备初始化、时钟与 UART 适配显式选择 VM

disk_tick、disk_legacy_init 和 disk_uart_io 增加 VM 参数。初始化的域身份、PIC 能力选择、UART 回调绑定、就绪标志、PIT 时间来源及 HPET 同步均选取同一 VM；普通 UART 与 REP OUTSB 的内存/设备选择一致。管理循环传入自己的 vm，尚未完全对象化的退出分发和 AP 装配显式传入现有单 VM，不再由这些适配内部读取全局对象。

时钟换算、回退拒绝、初始化后第一次 tick 的顺序和已有失败行为保持不变。PIC 路由切换、IRQ 身份与 VMCS 写回仍有运行器依赖，不声称整个 legacy I/O 已完全隔离。

legacy_owner 测试改为提取实际 tick/init 适配，链接真实 PIC/PIT/UART 模型，在普通/Windows 配置验证两个 VM 的回调绑定与能力、重复初始化拒绝、独立时间推进、回退失败和 HPET 回调目标。UART 适配测试增加普通字节 I/O 的两个 VM 选择。测试通过；四种构建与完整宿主回归正在运行，未执行真实 Guest 时钟或串口。

四种构建全部通过，日志 /tmp/syle-legacy-adapter-owner-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-legacy-adapter-owner-20261202-full.log，覆盖 REP OUTSB 去除 OS 限制与本轮旧式设备适配归属。

## PIC 路由切换显式归属与最终发布

disk_pic_route 和 disk_pic_entry_ok 显式接收 VM。路由准入仍使用原固件 IRQ 身份、quiet PIC 和旧 APIC 无在途事件约束；宿主控制能力与异常 bitmap profile 选择仍由运行器提供，未扩展路由能力。

原 route 在 VMCS bitmap 写入之前就覆盖 slave、初始化 runtime 并改变 LAPIC 路由。现使用局部暂存，所有准备成功后开始 route_busy，bitmap 写入成功且 guard 完整才发布三个对象与 active。准备失败不改变 VM 状态；写入失败或同步重入保留原软件状态、锁存 route_failed，不能重新路由或进入。guard 属于 vCPU legacy_pic，随既有整体快照/清零覆盖；统一进入门禁和 PIC 进入检查均拒绝路由失败/忙状态。

新增测试提取实际 route/entry 适配，普通和 Windows 配置下验证 VM 选择、回调期间尚未发布、准备失败不改状态、写入失败/重入禁止发布与重放、另一 VM 不受影响。模型/VMCS 操作用替身隔离；真实 PIC 所有权与 legacy 设备测试另外通过。新测试加入统一宿主入口，四种构建正在运行，本轮未重复完整宿主套件或真实路由切换。

四种构建全部通过，日志 /tmp/syle-pic-route-owner-20261202-{default,win,runtime,debug}.log。


## PIC 路由保留其他异常拦截所有者

disk_pic_route 显式接收 primary 控制能力和 DB 拦截策略；OS profile 选择留在装配调用点。路由读取现有 exception bitmap，仅更新其 DB/BP 策略并保留 UD 拦截，其余位保持原值，避免整值写入清除调试 PF 拦截而软件 armed 仍为 true。PFEC mask/match 不由路由操作。

读取失败或超出 32 位的字段值在写入前拒绝，不发布暂存对象；普通读取失败允许重试。读取回调重入或丢失 busy 会锁存 route_failed，写回失败同样保留失败状态并拒绝重新进入。路由仍依赖当前选中的 VMCS 与运行器 IRQ 身份检查，尚未成为通用多 VM 路由接口。

普通与 Windows 配置的实际路由适配测试通过，覆盖两种 DB 策略、保留其他拦截位、读取失败重试、非法字段值、读取重入及 guard 丢失；PIC 进入所有权和 legacy VM 隔离测试通过。四种 M2 构建及完整宿主回归正在运行。

四种 M2 构建全部通过，日志 /tmp/syle-pic-route-bitmap-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-pic-route-bitmap-20261202-full.log，覆盖路由最终发布和本轮异常位保留及读取 guard。未执行真实 VMX 硬件验证。


## PIC 进入准备与退出结算显式归属

disk_pic_before/disk_pic_after 显式接收管理循环的 VM，runtime、PIC master、window 和收据源均从同一对象取得。原全局 disk_irq5_receipts 移至 bsp.legacy_pic.irq5_receipts，随既有 legacy_pic 整体快照覆盖；鲜域重建和释放日志也使用所属 VM。历史 quiet 实验仍保留自身原始实现。

新增实际适配提取测试，以底层结算和 VMCS 替身验证两个 VM 的准备/窗口/统计隔离、未知退出凭据或结算失败不发布收据、不增加统计，以及无新 staged 事件不重复计数。测试加入统一宿主入口；真实 PIC runtime 进入所有权测试与路由测试同时通过。本次不改变底层退出凭据、来源限制或当前 VMCS 选择机制，尚未消除整个运行器的全局依赖。四种 M2 构建正在运行，本轮未重复完整宿主回归或执行真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-pic-adapter-owner-20261202-{default,win,runtime,debug}.log。


## 设备指令字节与数据使用同一 VM 内存

检查显式 VM 适配发现 disk_cpu_io 与 disk_uart_outs 仍调用全局 io_instruction_fetch：设备/数据归属虽已传参，指令字节却绑定 firmware_vm.memory。新增 vm_instruction_fetch，显式选择 VM 内存，原有未转换调用通过 io_instruction_fetch 包装继续选择现有单 VM。上述磁盘与 UART 路径直接调用新入口，使指令、数据和设备属于同一 VM。当前 VMCS 读取仍由运行器提供，调用方必须选中所属执行上下文；未宣称完成多 VM 调度或 nested 指令地址域拆分。

新增实际读取适配测试检查两个 VM、全部七个 VMCS 字段采集顺序以及每一处读取失败均不访问 Guest 指令内存。UART 和真实磁盘传输适配测试增加所选 VM 断言。首次测试替身数组参数形式与声明不一致导致编译警告，统一声明后通过；UART、磁盘及读取测试均通过，新测试纳入统一宿主入口。四种 M2 构建正在运行，本轮未重复完整宿主回归或真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-instruction-owner-20261202-{default,win,runtime,debug}.log。


## 旧式 I/O 分发显式选择 VM 与路由策略

disk_legacy_io 显式接收 VM、primary 能力及 DB 策略。指令读取、时钟推进、POST、ISA 空槽、UART、PIT、PIC 与 GPR 均从同一 VM 选择；profile 选择移至运行器调用点。现有 BSP 路由、端口范围、指令验证、IRQ 身份及 clock_sync 规则保留，后两者仍依赖运行器上下文，尚未提供独立多 VM 执行入口。

新增实际分发提取测试，验证两个 VM、两种 DB 策略、各设备目标与寄存器、空槽读取在 RIP 写回失败时不发布 AL、PIC 路由失败和分发前准入失败。测试不链接全局 firmware_vm，首次编译暴露两个遗留 disk_tick 全局参数，修正后通过；legacy 设备归属及 UART 测试通过。新测试加入统一宿主入口，四种构建和完整宿主回归正在运行。

四种 M2 构建全部通过，日志 /tmp/syle-legacy-dispatch-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-legacy-dispatch-20261202-full.log，覆盖近期 PIC 结算归属、指令读取归属和旧式分发变更。未执行真实 VMX。


## 时钟同步与失败隔离显式选择 VM

新增 vm_tsc_source_ready 与 vm_clock_sync，TSC 源身份校验、虚拟 TSC 采样、固件定时器、IRQ 路由接管/推进、PM 时钟及失败隔离均选择传入 VM。Windows 路由校验条件读取该 VM 的 interrupts.active，不再经全局 win_irq_active。旧式 I/O 与管理运行循环调用显式接口，其余调用暂由单 VM clock_sync/tsc_source_ready 包装承接。宿主 clock_source、BSP VMCS 身份、irq_identity 和观察器仍由运行器提供；未实现跨 CPU 时钟源或独立多 VM 调度。

新增实际同步函数提取测试，普通/Windows 配置覆盖两个 VM 的普通定时器与已接管路由、定时器转交、PM 推进、各阶段失败及另一 VM 状态不变、失败后不再采样、TSC 源 epoch 不一致，以及中断接管标志选取。底层时钟模型和 IRQ 身份使用替身，本测试验证装配归属与失败传播；测试及旧式分发测试通过，已加入宿主统一入口。四种 M2 构建正在运行；本轮未重复完整宿主套件或真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-clock-owner-20261202-{default,win,runtime,debug}.log。


## 时钟初始化按 VM 发布并校验首个采样

clock_init 显式接收 VM，准备流程的固件 APIC、PM 与虚拟 TSC 初始化使用同一 VM。宿主源准入增加 sample 回调存在检查及首次 sample 的 CPU/epoch 与源声明一致检查。VM 的 epoch/reference 在 ft100_mmio_init 成功后发布，初始化失败保留原值与原模型终止状态，不重置失败的计时器。

宿主 clock_source 仍属运行器，fast reference 启动发生在定时器初始化之前；本次不承诺宿主源或 fast reference 副作用回滚，也不实现可重入或并发初始化。新增测试提取实际初始化函数、链接真实 100MHz 虚拟定时器模型，在普通及 fast reference 配置覆盖两个 VM、缺失/失败源、错误频率、缺失采样回调、采样失败及 CPU/epoch 不一致、无效 gap、fast reference 失败、重复初始化和终止状态保留。初始化和同步归属测试通过，加入统一宿主入口；四种 M2 构建正在运行，本轮未重复完整宿主回归或真实 VMX。

四种 M2 构建全部通过，日志 /tmp/syle-clock-init-owner-20261202-{default,win,runtime,debug}.log。


## 参考时钟归宿主池并恢复后备绑定

将独立全局 m2_hv_ref 的类型提取为 core/firmware_reference_clock.h，状态归 host_pool.reference_clock；参考页、后备源、单调基线、序列和 VMX 转换参数属于宿主资源，未放入 VM 快照或鲜域清零。nested/Windows 转换及释放统计改用该对象。当前参考页仍按现有 VM 准备/释放时序获取和关闭，本次仅明确宿主所有权，不改变其租用时长。

采样回调不再忽略 ctx，而是用显式参考时钟对象完成后备或快速采样；安装时绑定 ctx，读取函数接受该对象并拒绝空页。成功停止参考页后，若源仍绑定该对象则恢复原 sample/ctx 与源属性，再清空资源记录。MSR 解绑或页释放失败保留对象和绑定供现有管理清理重试，不声称提供失败后的继续采样许可。

实际采样/停止函数测试使用页读取和 MSR/分配替身，在普通/Windows 配置覆盖两对象独立单调状态、后备采样失败/倒退、快速序列确认与复用、解绑/释放失败保留、成功恢复后备源以及重复停止。测试通过并加入统一宿主入口。四种 M2 构建及完整宿主回归正在运行。页分配阶段失败资源记录、并发采样/停止和实际外层 Hyper-V 页面交互仍需后续审查。

默认、Windows 与调试构建通过；runtime 多 vCPU 构建发现 AP 启动仍有四处旧变量引用。完整宿主回归先完成并退出 0（/tmp/syle-reference-clock-owner-20261202-full.log），随后将这四处参数读取改为 host_pool.reference_clock；runtime 重建通过（/tmp/syle-reference-clock-owner-20261202-runtime-fixed.log），参考时钟针对性测试再次通过。其余构建日志为 /tmp/syle-reference-clock-owner-20261202-{default,win,debug}.log。本轮完整回归完成于最后 AP 引用修正之前，最终 AP 分支由 runtime 构建验证；未执行真实参考页或 VMX 硬件。


## 参考页申请失败保留资源与分阶段关闭

参考页申请拆为 m2_hv_ref_page_start，分配成功立即写入宿主资源记录；映射失败与注册失败共用 stop 回收，释放失败不丢失页地址。attached 表示仍需确认 MSR 解绑，注册写入尝试前设置，成功清零 MSR 后清除；页释放重试不重复解绑。closing 在关闭开始时置位，采样、序列复用和新启动均拒绝处于关闭中的对象，只有资源全部释放后清空。未分配到页或失败后成功回收仍沿用原后备源，注册成功后才发布快速采样绑定。

扩展普通/Windows 测试覆盖分配失败、映射失败及释放失败、注册失败后的解绑/释放失败、成功页清零和绑定、资源存在时禁止再次申请、关闭过程中拒绝采样，以及重试只处理剩余阶段。测试使用实际 page_start/sample/stop 与宿主替身，不执行真实 MSR。参考时钟、初始化和同步测试通过，四种 M2 构建正在运行；本轮未重复完整宿主套件。仍要求 BSP 串行执行，尚未加入并发或回调重入协议。

四种 M2 构建全部通过，日志 /tmp/syle-reference-clock-cleanup-20261202-{default,win,runtime,debug}.log。


## 宿主参考时钟正式模块

将采样状态机、参考页申请与分阶段停止移至 host/reference_clock.c/.h，M2 正式源集直接编译。原 core/firmware_reference_clock.h 删除，宿主池包含新模块接口。模块接收显式对象和 allocate/map/write/release/read 操作，未引用 host_pool、PMM、VMCS 或运行器日志；状态布局与转换计算不再由 Guest OS 宏改变。运行器 firmware_host_reference.inc 保留 CPUID 能力发现、原生页序列/TSC 读取、操作适配及非页面 TSC scale 装配。

frc_sample 作为 lhcr_source 回调从 ctx 取得对象，读取函数在成功页绑定时安装；资源回收和后备恢复由 frc_stop 处理。操作表及对象需稳定，调用仍要求串行；本次不引入并发与重入同步。

参考时钟测试改为链接正式 C 模块，取消源码提取；原采样/清理故障矩阵继续通过，新增缺失对象/源/操作及读回调拒绝且不分配检查。普通/Windows 编译验证相同模块语义。四种 M2 构建与完整宿主回归正在运行。

四种 M2 构建全部通过，日志 /tmp/syle-reference-clock-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-reference-clock-module-20261202-full.log。未执行真实 MSR/参考页或 VMX 硬件验证。


## 参考采样身份、顺序与失败输出契约

参考页首次序列确认原先仅检查 ticks 是否落在前后后备采样之间，没有校验后备样本的 CPU/epoch；快速输出会重新填入源声明的身份，可能掩盖实际采样不一致。host/reference_clock 现统一检查每个后备样本的身份及不早于已发布参考时间，序列确认额外要求 after 不早于 before。新序列确认开始即撤销旧验证，全部条件通过后再发布新序列和转换参数。

无可用快速样本时也先用局部样本校验，失败不覆盖调用方输出或 last；序列验证可以被撤销。失败行为是当前采样拒绝，运行器仍负责按既有契约隔离 VM，不新增宿主时钟永久失败状态。

普通/Windows 模块测试覆盖直接后备、确认前采样和确认后采样各自的 CPU/epoch 不符，前后时间倒退、输出/last/另一对象保留，以及恢复后重新确认成功。参考模块、时钟初始化与同步测试通过，四种构建正在运行。本轮未重复完整宿主回归或真实参考页验证。

四种 M2 构建全部通过，日志 /tmp/syle-reference-clock-samples-20261202-{default,win,runtime,debug}.log。


## ISA 平台组合归入 platform/legacy_isa

linux_pic04_domain.c/.h 的实现已不含 Guest OS 条件，负责 PIC、PIT 与 COM1 的关联、UART 中断回调绑定、时钟推进及既有端口提交适配。迁至 platform/legacy_isa.c/.h，不保留旧路径转发；lpd_domain 与 lpd_* 接口、能力配置和提交顺序不变。其归属是平台设备组合，PIC 纯模型继续位于 devices/pic；现有 VMX qualification/RIP 适配仍在组合实现中，未宣称已完全分离设备语义和 CPU 提交。

M2 源集、VM/分发/宿主时钟引用、相关宿主测试和历史 persistent snapshot 依赖切换新路径。代码依赖检查未发现旧正式文件引用。ISA 域、PIC 组合、UART 分数时钟及旧式分发测试通过；四种 M2 构建与完整宿主回归正在运行。未执行完整历史镜像或真实硬件。

四种 M2 构建全部通过，日志 /tmp/syle-legacy-isa-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-legacy-isa-module-20261202-full.log，覆盖 ISA 路径迁移及近期参考时钟采样契约。


## PIC/PIT 设备访问与 CPU 提交分离

platform/legacy_isa 新增 lpd_pic_access/lpd_pit_access，输入是端口、方向、字节及设备时钟/现有中断状态约束，不接收 GPR、RIP、VMX qualification 或写回回调。设备访问在局部域上验证、操作和绑定，成功才发布，失败保留原域及输入输出字节。lpd_ports/lpd_pit_io 保留 CPU 编码检查，并在暂存域上调用设备接口，RIP 写回成功后才发布域和 AL。

linux_pic_mask 新增 lpic_access，抽出原受限从片初始化/掩码语义；旧 lpic_io_flags 包装保持原失败锁存和 CPU 写回顺序。ISA PIC 组合不再伪造寄存器和 capture 写回调用从片模型。IF/初始化等历史能力限制保留，此轮没有扩展双 PIC 能力，也未修改 UART 事务或统一 RF/遮蔽退休。

新增直接链接设备组合的测试，比较纯设备访问与 CPU 适配的 PIC 主/从初始化、掩码读取、PIT 编程与计数读取结果；检查纯访问不触发 CPU 写回、非法端口/回退时钟不改原状态、RIP 写回失败不发布设备或 AL。新测试、PIC 组合、UART 分数时钟及 PIC 初始化测试通过，加入统一入口。四种构建及完整宿主回归正在运行。

PIC 掩码分发测试通过。四种 M2 构建全部通过，日志 /tmp/syle-isa-device-access-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-isa-device-access-20261202-full.log。尚未执行真实 PIC/PIT 或 VMX 硬件验证。


## UART 设备访问在退休之前完成暂存与校验

新增 lpd_uart_access，按端口/方向/字节操作暂存域中的 UART 模型，更新接收活动、配置/FIFO 重置对应的分数时钟状态，再同步该暂存域的 PIC IRQ4 并验证域。成功才发布域与读取字节，不依赖 GPR/RIP/VMCS。lpd_uart_io 保留原 DX 字节编码限制，先完成设备访问，RIP 写回成功后发布域及 AL。

旧组合经 lurt_guest_io 先写 RIP，再同步 IRQ、调整时钟并验证域；新路径把这些设备准备步骤移到退休前，IRQ 仅同步最终暂存状态，不向真实域发布中间电平。独立 linux_uart_runtime 的原接口仍用于其他调用方，本轮未改变其提交契约。仍要求调用方对 CPU 写回失败禁止再次进入，不扩展字符串编码或 RF/遮蔽退休。

扩展真实 ISA 组合测试，比较 UART 分频、LCR/FIFO/IER、发送、IIR/LSR/MSR 读取及接收读清除的设备/CPU 路径结果；验证接收读清除与发送在 RIP 写回失败时均不发布状态或 AL，立即数编码和无效端口拒绝不写回。组合测试、UART 分数时钟与 REP OUTSB 适配测试通过。四种构建及完整宿主回归正在运行。

四种 M2 构建全部通过，日志 /tmp/syle-uart-device-access-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-uart-device-access-20261202-full.log。未执行真实 Guest 串口或 VMX 硬件验证。


## ISA CPU 适配独立归入 vcpu/legacy_io

将 lpd_ports/lpd_pit_io/lpd_uart_io 及编码验证、RIP 提交、域/AL 发布迁入 vcpu/legacy_io.c/.h。platform/legacy_isa.c/.h 仅声明和实现设备组合、端口语义、时钟及收发；不再含 GPR/RIP/VMCS 写回参数或代码。执行模块显式依赖平台设备接口，调用方显式包含执行头，不通过平台头转发旧接口。现有 lpd_* 名称和失败时禁止重入的调用契约保留。

M2 源集直接编译新模块，相关宿主脚本链接执行模块，freestanding 循环增加其独立编译，persistent snapshot 加入新源/头依赖。设备/执行对照、VM 归属、UART 时钟与 REP OUTSB 测试通过；四种构建及完整宿主回归正在运行。其他底层历史模型头仍同时声明各自 CPU 适配，本次不宣称全 HV 设备依赖已完全分层。

四种 M2 构建全部通过，日志 /tmp/syle-legacy-io-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-legacy-io-module-20261202-full.log。未执行完整历史镜像或真实 VMX。


## PIC/UART 设备头不再导入 CPU I/O 接口

linux_pic_mask.h 仅保留状态、寄存器访问与设备准入；lpic_io/lpic_io_flags 声明移至 vcpu/pic_mask_io.h。linux_uart_runtime.h 改为直接包含 UART 模型头，仅声明设备/IRQ 桥接操作；lurt_guest_io 声明移至 vcpu/uart_runtime_io.h，模型 I/O 头只由需要 lumio_apply 的实现显式包含。调用方和历史实验补入明确执行头，persistent snapshot 增加新头依赖。实现体暂仍在原 C 文件，此轮完成公共依赖边界，不声称全部底层实现已物理分离。

预处理 ISA 平台头确认不再导入 lpic_io、lurt_guest_io、lumio_apply 或 lpd_* CPU 适配入口。PIC 掩码分发、真实 UART runtime IRQ 桥接以及 ISA 设备/执行对照测试通过。四种构建正在运行；这是头文件依赖调整，本轮未重复完整宿主套件或历史镜像。

四种 M2 构建全部通过，日志 /tmp/syle-device-execution-headers-20261202-{default,win,runtime,debug}.log。


## 受限 PIC 执行实现迁入 vcpu

lpic_io/lpic_io_flags 及其 canonical RIP/qualification 检查移至 vcpu/pic_mask_io.c，使用已独立的执行头；linux_pic_mask.c 仅包含纯设备访问、初始化、掩码及现有 IF 准入语义，不再导入执行头或包含 VMCS/RIP 提交。既有错误锁存和写回后发布顺序不变。M2 源集及所需源局部定义、链接 CPU 适配的宿主脚本、persistent snapshot 依赖同步新增实现。

LINT0 静止检查、ISA 设备组合和 UART 时钟等纯设备使用者保持不链接 PIC 执行模块；固件 PIC 适配与 PIC 分发测试显式链接。上述固件适配、LINT0、ISA 对照及 PIC 掩码分发测试通过。四种构建及完整宿主回归正在运行。设备支持范围仍为原受限模型，本次不扩展 PIC 功能或验证历史镜像。

四种 M2 构建全部通过，日志 /tmp/syle-pic-io-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-pic-io-module-20261202-full.log。未执行真实 PIC/VMX 硬件。


## UART 执行实现归入 vcpu

linux_uart_model_io.c/.h 迁至 vcpu/uart_model_io.c/.h，lumio_apply 接口与提交语义保持不变，不保留旧路径转发。lurt_guest_io 从 linux_uart_runtime.c 移至 vcpu/uart_runtime_io.c；设备运行时只保留初始化、收发、时钟、调制解调器输入及 IRQ 重试。两类操作共用 devices/uart/runtime_internal.h 的既有 begin/reject/sync 保护，避免为源码拆分复制或改变回调和 pending 契约。内部头不是公共设备 API，不提供跨 CPU 同步。

M2 源集、执行调用方、宿主链接脚本与历史 snapshot 依赖更新。ISA 组合、VM 归属和 UART 分数时钟测试不再链接 UART CPU I/O 源；其余 standalone UART 执行及 Guest 分发显式链接。上述测试、256 值 LCR 语义矩阵、UART 纯模型/model I/O/runtime 测试通过。四种构建及完整宿主回归正在运行，未执行历史镜像或真实硬件。

四种 M2 构建全部通过，日志 /tmp/syle-uart-io-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-uart-io-module-20261202-full.log。


## UART 设备模型与运行时归位 devices/uart

linux_uart.c/.h 迁至 devices/uart/model.c/.h，linux_uart_runtime.c/.h 迁至 devices/uart/runtime.c/.h；与已有 runtime_internal.h 形成设备目录，CPU 访问继续由 vcpu/uart_model_io 和 vcpu/uart_runtime_io 承接。旧路径删除，不保留转发。linux_uart/lurt 符号暂保留，避免把目录归属调整与 API 全量改名混在一起；模型能力和行为不变。

M2 源集、全部已定位头文件/源码引用、宿主脚本、历史源码增量及显式 EFI archive 依赖切换新路径；persistent snapshot 增加设备模型源/头。检查未发现旧正式路径引用。ISA 组合、VM 归属、UART 分数时钟、256 值 LCR 语义矩阵、纯模型及执行/IRQ 桥接测试通过。四种构建与完整宿主回归正在运行，历史 Make 的完整冻结构建未验证。

四种 M2 构建全部通过，日志 /tmp/syle-uart-device-module-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-uart-device-module-20261202-full.log。


## 受限 PIC 与 PIT0 纯模型归位设备目录

linux_pic_mask.c/.h 迁至 devices/pic/masked.c/.h，pit0.c/.h 迁至 devices/pit/channel0.c/.h。两者均已不含 CPU 提交实现，ISA 平台组合只依赖 devices 下的 PIC/PIT/UART 接口，PIC CPU 适配继续位于 vcpu/pic_mask_io。旧路径删除，lpic/pit0 符号、PIC 初始化/掩码准入和 PIT 模式/边沿语义保持不变。

M2、设备与执行头、宿主脚本、显式 archive 源依赖和 persistent snapshot 文件集合同步新路径；检查未发现旧正式源码路径引用。ISA 对照、PIC 固件访问、LINT0 静止检查与 UART 分数时钟测试通过。PIT 模型/时钟事务、四种构建和完整宿主回归正在运行；未执行历史冻结镜像或真实设备硬件。

PIT 模式和 PIC/PIT 时钟事务测试通过。四种 M2 构建全部通过，日志 /tmp/syle-pic-pit-device-modules-20261202-{default,win,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-pic-pit-device-modules-20261202-full.log。


## ISA 执行提交合并与失败归属核对

核对正式运行器：BSP dispatch 失败、AP step/group 失败均进入 fmg_failed_step，锁存 vm->control.failed；后续管理运行入口检查并拒绝 failed VM。因此当前串行运行约定下，不把 CPU 写回失败标志加入纯设备域，保留执行/管理层拥有禁止继续运行的责任。此结论不提供任意调用者或回调重入的隔离保证。

vcpu/legacy_io 的 PIC/PIT/UART 三条路径共用 retire，集中 RIP 写回、域发布与 UART 回调重绑定、AL 低字节发布顺序。设备准入/暂存仍由各路径负责，写回失败不发布设备或 GPR。仍是既有 RIP 提交，不扩展 RF/遮蔽或调试交付语义。

ISA 对照测试增加写回回调内检查：原域和 GPR 在硬件提交完成前保持未发布；既有读取/发送失败不发布断言继续通过。REP OUTSB、UART 时钟及真实 PIC/Guest 分发组合测试通过。四种构建正在运行，本轮未重复完整宿主套件或真实硬件。

四种 M2 构建全部通过，日志 /tmp/syle-legacy-io-retire-20261202-{default,win,runtime,debug}.log。


## PIT 通道 2 模型与 CPU 适配分离

linux_pit2.c/.h 拆为 devices/pit/channel2 与 vcpu/pit2_io，旧路径删除。设备提供 lpit2_init/access/advance，只接收单调 PIT tick 和端口访问；执行模块保留 qualification、canonical RIP、CPL 检查及 RIP 写回后发布设备/GPR 的顺序。写回失败仍锁存原有 failed 状态，不扩展 RF/调试退休语义。

原设备时间上限 UINT64_MAX/1000 来自合成 RDTSC 的 tick*1000；现将溢出拒绝留在 RDTSC 适配，设备本身允许完整 uint64 时间范围且拒绝倒退。通道 2 仍限二进制 mode0 低/高字节访问，未新增通道或工作模式。M2、正式调用方、宿主测试与 persistent snapshot 更新依赖。

定向测试通过：覆盖最大 tick、从零跨越到最大 tick、时间倒退不发布、RDTSC 上限拒绝不发布，以及 VM 时间/设备归属和同级对象隔离。四种构建日志均已到 EFI 产物生成（/tmp/syle-pit2-device-module-20261202-{default,win,runtime,debug}.log）；旧调用退出码未恢复，不补记退出码。完整宿主回归重新运行，日志 /tmp/syle-pit2-final-contracts-20261202.log，等待其明确退出结果。未验证真实 PIT/VMX 或完整历史镜像。

后续待清理证据：runtime/firmware.c 的 pm_delay_* 全局采样状态以固定 RIP 0x70c236e/0x70c231b 和 qualification 0xb008000b 识别 OVMF 延迟循环；hv/cmake/M2.cmake 仍声明 FPM_DELAY_EXIT_CAP。当前核查确认这些条件参与日志采样，尚需核对全部引用后决定实验归档或实例化诊断接口，不能直接把它们当成设备寄存器语义迁移。

PIT2 拆分后的完整宿主回归已结束，退出码 0，日志 /tmp/syle-pit2-final-contracts-20261202.log。此结果覆盖宿主契约套件，不代替真实 VMX/Guest 启动验证。


## 移除正式运行器的固定 OVMF PM-delay 探针

核对 pm_delay_* 全部引用后确认：固定 RIP 0x70c236e/0x70c231b、端口/qualification 和 EBX/EAX 差值只用于识别已知固件延迟循环、输出快照及抑制重复日志，不决定 PAUSE/PIIX PM 的设备或指令提交。delay_new_target 触发的 rtc_observation 是忽略返回值的只读诊断，不采样时钟、不更新 Guest 页表。移除这两段地址特定探针和七个全局采样变量，正式运行路径不再解释这些 Guest 寄存器的程序含义。

替换为 VM.trace_quiet：每轮 BSP 运行根据现有退出计数计算，前 16 次及每 256 次保留诊断，其余进行采样；VM 重新初始化时清零。失败结果和待处理中断/服务中中断的既有日志条件保留。采样只影响文本日志，不改变时钟推进、设备访问、RIP 提交或退出预算。其读取适配仍使用当前正式单 VM 运行器，未宣称解决全部全局运行上下文。

FPM_DELAY_EXIT_CAP 在正式运行器仅用于检查历史诊断配置数值，未用于管理运行预算，已从该运行器与 HV M2 配置移除。旧探针生成逻辑保留在 experiments/m2-snapshots/pm-delay-progress/prepare.py，未修改或验证其历史镜像。OVMF 日志前缀和其他 RTC 栈诊断尚待后续整理。

PAUSE（含 real-mode、CPL3 和失败提交）、PIIX PM 与 IRQ window 宿主测试通过。default/win/runtime/debug 四种 M2 构建退出码均为 0，日志 /tmp/syle-generic-trace-20261202-{default,win,runtime,debug}.log。本轮不重复完整宿主套件，未执行真实 VMX/Guest 启动验证。


## RTC 访问不再依赖自动 Guest 栈探针

发现正式 firmware_cmos_port 在首次 TSC 提交后的秒寄存器读取前调用 rtc_observation，并把诊断读取 VMCS 失败作为端口访问失败返回。该函数还匹配固定 Shell 返回地址、指令字节和全局数据地址来报告倒计时。虽然不更新 Guest 内存或时钟，这条失败依赖使设备访问受到程序布局诊断的影响。

删除正式运行器中的自动触发、rtc_observation、tsc_commits/rtc_data_reads/rtc_first_stack_done 三个全局状态和重置；RDTSC 提交不再递增仅用于该探针的计数。原探针保存为 experiments/m2-snapshots/pm-delay-progress/rtc_probe.inc，明确标注仅是历史上下文片段，不参与构建。通用 firmware_observer_stack 及其测试仍保留，正式 M2 不再链接该未使用模块。CMOS 必需的时钟、VMCS 和编码校验保持原逻辑，其他诊断路径尚未全面清理。

验证：四种 M2 构建退出码均为 0，日志 /tmp/syle-rtc-probe-removal-20261202-{default,win,runtime,debug}.log。firmware_cmos、linux_rtc_dispatch 和 firmware_observer_stack 测试通过。CMOS 脚本的 default 子测试原先仅搜索 krnl，导致已迁至 hv 的 linux_rtc.h 无法找到，已修正搜索路径后重跑全部子步骤成功。本轮未重复完整宿主套件或真实 Guest 启动。
