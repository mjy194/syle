# Syle HV 设计规范 · domain、vp 与 slat

本文取代旧版 HV 核心类设计，作为后续迁移的目标规范。第 8 节记录第一阶段实际入口与尚待迁移的边界。文中的执行示例为伪代码，公共签名以 [HV 接口说明](../../include/hv/README.md) 及导出头为准。

**HV 负责建立、配置、运行和安全撤销硬件虚拟化环境。** VMM 决定一台 VM 可以使用哪些资源，VM 决定来宾看见什么、哪个 vCPU 可以运行，Kernel 提供物理硬件服务。HV 将这些决定落实为可检查的硬件状态。

## 1. 谁持有什么

```text
hv
├── caps、host_ops
└── backend
    ├── session[pCPU 0]
    └── session[pCPU 1]

domain A ──绑定──► hv            VM A
├── vp 0    ◄───────借用──────── vcpu 0
├── vp 1    ◄───────借用──────── vcpu 1
└── slat A  ◄─────受限视图────── vmem A

domain B ──绑定──► hv            VM B
├── vp 0    ◄───────借用──────── vcpu 0
└── slat B  ◄─────受限视图────── vmem B
```

图中 `domain` 的存储由上层提供，HV 建立并校验它与宿主的绑定。每个域拥有自己的 VP 槽和主 SLAT。图示表达多 VM 的隔离要求，当前多 VM 并发能力仍需单独验证。

| 角色 | 唯一负责的状态 | 生命周期边界 |
|---|---|---|
| `hv` | 后端选择、能力、宿主回调、后端代次、活动资源登记 | 宿主启用至所有依赖安全解除 |
| `domain` | 一个虚拟化域的成员、主 SLAT、执行准入和在途引用 | 普通 VM 对应一个域，由 VMM 协调创建和关闭 |
| `vp` | Virtual Processor 的硬件执行状态，包括控制结构、寄存器、事件注入和绑定记录 | 与域内一个已安装的 `vcpu` 一对一关联，域拥有存储 |
| `slat` | Second Level Address Translation，管理 GPA 到 HPA 的二阶段页表、权限和失效进度 | 同域多个 VP 共享，最后一个硬件引用和借用离开后才能回收 |
| `session` | 某个逻辑处理器上的虚拟化使能状态、当前控制结构和恢复信息 | 每个已启用的 pCPU 一份，后端私有，可跨 VM 分时使用 |

`caps`、`controls`、`exit` 是能力、配置和退出信息。继续使用现有值类型，避免另建管理对象。`hv`、`domain`、`vp`、`slat` 是对外概念，`session` 不作为 VM 可操作的公共句柄。

### 两种处理器与一条执行关系

`vcpu` 和 `vp` 表达同一虚拟处理器。VM 保存来宾可见的 halted、等待 SIPI、虚拟 LAPIC 和待处理 IRQ。VP 保存硬件可恢复状态。VM 通过受保护的访问取得寄存器快照或提交更改，避免两份可独立修改的寄存器真值。

`krnl::cpu` 管理物理处理器的启动、IPI、异常和停驻。`session` 只记录该核的硬件虚拟化状态。物理在线、worker 可接收工作、session 可执行 Guest 分别检查。关闭一个域不能停掉其他域仍在使用的 session。

| 硬件角色 | Intel VMX | AMD SVM 目标 |
|---|---|---|
| `session` | VMXON 区域、根模式、当前 VMCS 记录 | SVM 使能、宿主保存区 |
| `vp` | VMCS、通用寄存器、MSR 与 XSTATE | VMCB 及相关寄存器状态 |
| `slat` | EPT、EPTP | NPT、嵌套页表根 |

AMD 列说明抽象对应关系。未接通的硬件入口继续返回 `hv_status::unsupported`。

## 2. 分层与依赖

| 层 | 决策与责任 | 交给下一层的内容 |
|---|---|---|
| VMM | 唯一对外的 VM 电源状态、生命周期、CPU 准入、物理内存授权与设备分配 | 已授权的资源和运行许可 |
| Machine | 在 VMM 控制下装配和拆卸机器，调用窄平台回调 | 装配参数与操作结果 |
| VM | vCPU 选择、Guest 时钟、IRQ、Guest IPI、内存布局、设备模型和退出处理 | 指定 VP、获准的 pCPU、映射和事件请求 |
| HV | 校验域成员与执行资格，管理硬件绑定、进入退出、地址转换和失效 | 通过 `host_ops` 请求物理服务 |
| Kernel Host Glue | 注入平台能力，转换 APIC ID 与 pCPU ID，绑定 AP worker，持有宿主资源 | 物理 CPU、页面、PCI、IOMMU 等操作 |

生产源码的依赖方向保持 `krnl/hv_host_* → mach → vmm → vm → hv`，VMM 也可使用 HV 公共契约。运行时反向调用通过注入的 `host_ops` 完成。HV 不包含 VM、VMM、Machine 或 Kernel 的实现头。VM、VMM 和 Machine 不接触厂商后端及 Kernel 私有实现。VMX 后端仅在 [宿主装配](../../krnl/hv_host_mach.cpp) 和 [Nested 装配](../../krnl/hv_host_nested.cpp) 接线。

## 3. 一次执行如何完成

以下伪代码表示责任分配。每个操作都要检查返回值，进入失败时按第 7 节处理。

```text
VMM    为 VM 授权 CPU 集合、宿主页面与设备，申请 domain
HV     建立 domain 和主 slat，创建域内 vp，按需启用目标 session
VM     安装 vcpu 与 vp 的关联，通过受限视图建立 RAM、ROM、MMIO 布局
VM     在 VMM 许可内挑选 runnable vcpu，取得单次或并行执行资格
Host   将已准入的工作派发到目标 pCPU，必要时由本核直接执行
HV     校验 domain、vp、slat、session，装载状态并执行，返回 exit
VM     处理 exit，完成同一 vCPU 的寄存器和 I/O 事务
Host   收齐远端完成记录，归还本轮借用，向 VMM 报告结果
```

- **准入**。先取得 VM 执行保护，再取得域成员保护。域验证成员身份、槽位代次和运行掩码。拒绝准入时不消费 IRQ、推进计时器或提交 I/O。VM 在保护范围内选择成员，保留全部停驻时的有界时钟服务语义。
- **互斥**。同一 VP 同时最多在一个 pCPU 上运行。同一 pCPU 同时最多运行一个 VP。已绑定的 VP 可以暂时不运行。域内 VP 编号可在其他域重复，任何成员查找都要带域身份。
- **退出**。同步处理覆盖 `stage → 原 vCPU 硬件状态提交 → publish`。硬件提交失败时取消未发布的设备变更，并按故障路径收尾。每个结果只能提交一次。VM exit 本身不能证明整个回合已经完成。
- **停止**。先关闭新准入，再等待已准入的回合及 I/O 退役。并行轮次在最后一个 AP 交还引用前必须保留成员保护、执行许可、参数和结果。等待超时不能让栈上 `parallel_round` 提前析构。可使用常驻轮次槽，或在返回前证明所有借用已结束。

### 绑定、迁移和 Nested

首次绑定在目标核成功装载后公布。迁移先检查目标能力、XSTATE 版本与掩码，再冻结新执行、排空借用、在原核确认解除绑定，最后在新核绑定。固定归属期间拒绝普通迁移。硬件操作结果未确认时保留实际完成阶段和原始资源，禁止猜测绑定已转移。

后端持有硬件长期引用的 MSR 切换列表和扩展状态，不能保留调用方临时数组。Nested 路径分别记录 L1 可见的 VMCS12、硬件 shadowing 和 L0 执行使用的 VMCS02。反射退出时校验 VP 与控制结构身份。迁移和销毁前先排空 L2，解除 VMCS02 和 EPT02 的硬件引用。VM 负责来宾可见的编排，厂商后端负责硬件切换与恢复。

## 4. 跨核执行契约

复用 [smp_ops](../../include/hv/hv_types.hpp) 和 [物理 CPU 服务](../../include/krnl/cpu.hpp)。Host Glue 负责平台派发，HV 持有请求引用的虚拟化资源。暂不增加 `hvsmp`、`hvsched` 或公共 `executor`。

| 观察结果 | 调用者可以做什么 |
|---|---|
| 目标离线、忙、确定未执行 | 释放本次尚未交付的参数，按上层规则重试 |
| 已完成 | 领取本次结果，另行检查 VMCLEAR、INVEPT 等操作是否成功 |
| 超时且未确认 | 保留参数、结果、域、VP、页表和相关物理页，禁止重复提交同一操作 |
| 目标故障或结果不可判定 | 隔离受影响资源，只有在证明硬件引用已解除后才允许回收 |

请求身份必须在所有提交者之间可区分，例如由槽管理者分配 `(目标核, 槽, 代次)`。完成记录保留到对应调用者确认领取。原核直调遵守相同的结果语义。`kick_pcpu` 只发通知；等待者不能持有目标回调所需的锁。

[物理 worker](../../krnl/cpu/workers.cpp) 每核一个 mailbox。BSP 和同组 AP 可以向其他轮询核提交 `worker_call`。提交者先占槽，再写常驻参数并发布任务。正常完成后由提交者复制结果并释放。超时后只有执行核可在最后一次参数访问之后发布回执并归还槽。普通 `wait` 无权领取这种结果。IPI 唤醒模式保留 BSP 的 `call`、`wait`、`park` 接口。生产轮询模式只对 kick 发 EOI，工作由 AP 循环领取。

### BSP 协作执行的所有权核对

| 现有入口 | 变更范围 | 保持的约束 |
|---|---|---|
| `krnl_broadcast_invept` 遇活动远端 BSP 直接失败 | Host Glue 在启动时注册单一失效回调。CPU 服务按值传递根标识 | 不开放到 BSP 的通用指针调用。每个活动核都必须确认成功 |
| `worker_call::join` 只等待 AP | BSP 等待期间可领取 CPU 服务中的请求，复用 mailbox 状态转换 | 仅未领取请求可以撤回。执行中超时仍占槽，执行完成才能复用。无中断上下文执行 |

## 5. SLAT 与隔离

```text
Guest CPU    GVA ──Guest 页表──► GPA ──域的 SLAT──► 获授权的 HPA
直通设备                        IOVA ──IOMMU 域──► 已固定的 HPA
```

VMM 管理物理页授权。`vmem` 描述 GPA 区间和来宾用途。SLAT 校验授权、范围、权限与缓存属性，管理页表页及转换一致性。`vmem` 只借用受限视图，不能释放 SLAT 根，也不能把任意 HPA 加入映射。

例如域 A 和域 B 都可映射 GPA `0x1000`。两者使用各自的根和各自获准的物理页。仅在 VMM 显式授予共享权时才允许指向同一页。域内 VP 共用主根，Nested 可另持派生根。

撤销映射、收紧权限或复用页面时，SLAT 必须覆盖所有可能缓存旧转换的核，包括 BSP、历史运行核和当前核，或通过等价的代次检查阻止旧转换再次被使用。无法覆盖任一目标时保留旧 backing 并拒绝不安全的复用。`VMCLEAR` 处理单个控制结构，`INVEPT` 处理共享 EPT 转换，二者不能互相替代。

## 6. 设备与 DMA

[物理 PCI 函数](../../krnl/devices/pci/function.cpp) 持有配置快照、[物理中断表](../../krnl/devices/pci/interrupts.cpp) 和 [DMA 映射](../../krnl/devices/pci/dma.cpp)。[控制器复位](../../krnl/devices/pci/reset.cpp) 和 [诊断](../../krnl/devices/pci/diagnostics.cpp) 单独实现。[Host Glue](../../krnl/hv_host_pci_vtd.cpp) 连接 Guest 路由、IRQ 分配与共享 VT-d 根。所有设备静默后才可重建共享根。部分安装的根单独保留重试标志，避免首次映射失败时丢失清理责任。每段 DMA 只登记一次。解除映射成功而 IOTLB 失效失败时，重试只执行失效。

| 责任 | 当前归属 |
|---|---|
| 库存分类、保留宿主设备、选择 Guest 槽位 | VMM `devmgr` |
| Guest BDF、BAR 地址布局、配置空间、MSI-X 表影子和 MMIO 路由 | VM 设备模型 |
| PCI 探测、控制器复位、物理 MSI-X、配置快照及恢复 | Kernel 物理设备所有者与 Host Glue |
| DMA 页固定、IOMMU 域绑定、IOTLB 失效和撤销确认 | 物理隔离资源所有者与 IOMMU 驱动，明确保留独立失败记录 |
| I/O 拦截、退出信息和硬件事件注入 | HV 的 VP 与厂商后端 |

VM 设备模型通过受限回调访问物理 BAR，不能持有宿主 MMIO 虚拟地址或直接操作物理端口。BAR 探测时局部保存并恢复原值。撤销时按逆序恢复 PCI Command、受管 MSI 字段、MSI-X 控制及 PMCSR。IOTLB 失效未确认时保留 DMA 固定页，禁止新绑定和中断重编程。CPU 的 SLAT 失效不能代替 IOTLB 确认。

## 7. 生命周期和失败恢复

每种硬件资源分开记录已取得所有权 `held` 和可供执行 `ready`。先占槽，再分配和激活。只有完整成功才发布 `ready`。预检拒绝不改变状态。部分失败按依赖逆序回滚，回滚失败保留 `held`、代次、失败阶段和依赖，允许受控清理重试。

**关闭单个域**。VMM 关闭新准入并排空在途执行，再按以下顺序清理。

1. 停止设备发起 DMA，撤销 PCI/DMA 并确认 IOTLB 刷新。失败时保留设备和依赖资源。
2. 在所属核排空 L2、清理 L2 控制结构、解除并销毁 VP。任一步失败即停止向下释放。
3. 关闭总线借用、块设备及 Guest 内存视图。总线或块设备关闭失败必须报告，同时允许独立的内存清理继续。只有 `vmem` 已解除映射和借用，才可关闭 SLAT。只有 SLAT 已释放且不再 `held` 或 `ready`，才可归还相应 RAM 授权。独立记录未释放的 L2 backing 并重试。

**关闭整个宿主环境**。确认所有域、DMA 引用、硬件请求和派生根已排空，在所属核逐一关闭 session。全部成功后才撤销后端分派与 `host_ops`。新一代后端禁止旧句柄重新入场。延后清理须保留原所有者身份及所需回调。

内核运行路径使用 freestanding C++20、固定容量存储和零初始化 `.bss` 池，禁用堆分配、异常、RTTI 和全局动态构造。使用显式 `close` 或 `try_close` 报告失败。析构发现活动硬件资源时 fail-stop。池按槽追踪占用与隔离，乱序清理和 `reap` 后必须能恢复全部容量。

## 8. 当前实现与迁移表

第一阶段采用 `syle::domain`、`syle::vp`，保留 `syle::hv` 作为宿主根。旧 C++ 类型及头文件已退役，C ABI 保持不变。管理者串行调用 `get_vp`，取得的指针只在槽位仍受保护时有效。VM 运行时持有成员保护，直到退出处理完成。

| 实现入口 | 当前职责与边界 |
|---|---|
| [hv](../../include/hv/hv.hpp) | `create_domain` 取得受管 SLAT 槽。`shutdown_backend` 遇到活动根、宿主资源或显式启用的 CPU 时返回 `busy`，保留分派供清理 |
| [domain](../../include/hv/domain.hpp) 与 [域实现](../hv/domain.cpp) | 原 `hvm` 的固定存储和执行准入。`init_slat` 后才能 `create_vp`。先解除 VM 挂接，再 `destroy_vp`，最后关闭域 |
| [vp](../../include/hv/vp.hpp) 与 [vmx::vp](../hv/vmx/vp.cpp) | 原 `hvcpu` 的通用执行契约与 Intel 执行实现。VMCLEAR 使用实际目标核，跨域共享单调的远端请求编号 |
| [domain::slat](../hv/slat.hpp)、[视图与根](../hv/slat.cpp) 和 [EPT](../hv/vmx/ept.cpp) | 原 `hvm::hvmem` 拆出为域私有 SLAT。VM 通过 `domain::slat_view` 借用。第三阶段在视图代次校验之外加入 [VMM 逐映射授权](../vmm/memmgr.cpp) |
| [vmx::session](../hv/vmx/session.cpp) | 原 `vmx::pcpu` 的驻核所有者。保留底层 `vmx_session` 传输状态。物理 AP 先上线，宿主资源获取时再启用 VMX。激活失败但页面仍被占用时，保留原核清理能力 |
| [内核 PCI](../../krnl/devices/pci/) 与 [PCI/VT-d Glue](../../krnl/hv_host_pci_vtd.cpp) | 按第 6 节拆分。回滚失败时保持物理槽和依赖，等待显式重试 |
| [Host SMP](../../krnl/hv_host_smp.cpp)、[Host 装配](../../krnl/hv_host_mach.cpp) 与 [通用 worker](../../krnl/cpu/workers.cpp) | 保留 `smp_ops` 边界。Host Glue 持有 VMX 就绪状态、轮次凭据和常驻参数，CPU 服务独占派发与回执 |
| [VM 执行](../vm/vm.cpp) 与 [并行轮次](../vm/vm.hpp) | VM 持有来宾执行策略。调用方保留轮次直到最后一个 AP 退役，覆盖超时与部分派发失败 |

跨核请求使用 [worker_call](../../include/krnl/cpu.hpp)。超时后，外部请求的退役回执保留到原提交者领取，回执满时拒绝新外部请求。宿主内部请求使用常驻参数。并行轮次在 [宿主生命周期管理](../../krnl/hv_host_lifetime.hpp) 中保留到全体 AP 排空。

AP 发起 INVEPT 时，若 BSP 会话活动，先通过 `request_bsp` 取得 BSP 的失效确认，再处理本核和其他 AP。BSP 仅在 `worker_call::join` 等待时执行启动期注册的 `krnl_bsp_invept`。若 BSP 没有进入等待、请求槽忙、失效执行失败或任一活动 AP 无法确认，广播返回失败。`call_on_pcpu` 仍拒绝对 BSP 的任意远端调用。验证范围见第 9 节。

### 第二阶段迁移前核对（基线 `96f5b5ca`）

| 基线所有者 | 迁移目标 | 退役条件 |
|---|---|---|
| `krnl/hv_ap_request.hpp`、`hv_host_smp.cpp` 的专用入口和 `cpu/workers.cpp` 的 mailbox | `krnl::cpu` 统一占槽、执行、完成、超时交接和退役领取。Host Glue 保留 VMX 就绪和驻留参数，VMM 保留轮次许可 | 单一物理队列覆盖外部请求、session、失效与串行/并行 STEP。验证竞争、迟到回执、故障排空及 KVM 重建 |
| `hvpp/hv/hvdev.*` 的 PCI 配置、BAR、复位、物理中断和诊断 | 内核物理设备模块，由 `krnl/hv_host_pci_vtd.cpp` 绑定。VM 继续管理影子表，VMM 继续仲裁槽位 | 生产调用者直接使用物理所有者，探测和配置恢复、IRQ 屏蔽及重试有测试，旧类和源文件退出构建 |
| `hvdev` 的 DMA 数组和 Host Glue 的 `dma_spans` | 内核 DMA 所有者保存每段撤销进度，VT-d 驱动负责真实映射与失效 | 失败不丢记录，不提前释放授权，清理重试跳过已完成的解除映射，支持乱序回收和满容量重建 |

### 第三阶段迁移前核对（基线 `5ca246fa`）

| 基线入口 | 归属与退役条件 |
|---|---|
| `hv_types.hpp`、`hv_backend.hpp` 的 PCI/IOMMU 操作与能力 | 物理接口归内核 PCI 服务。核对全部调用者，保留真实能力检测，删除 HV 中无消费者的转发 |
| `domain::slat_view` 和 `vmem` 的原始 HPA 映射 | VMM 负责授权，域持有校验入口。映射和后续变更都须受范围、代次、权限、缓存类型约束，失效失败保留引用 |
| `vmx/vp.cpp` 与 `session.cpp` | Intel VP 持有 VMCS 状态，session 持有驻核资源。分离可独立验证的操作，保持私有依赖方向与 C ABI |
| `vmx/vp_nested.cpp` 的 `sync_l2_ctx`、`clear_l2` 和 `hv_host_nested.cpp` | Intel 后端管理嵌套状态与恢复，Host Glue 保留 VMCS02 背页。超时或恢复失败保留原核、原 PA 和未清除计数，确认清除后才允许回收 |
| `domain.cpp` 和宿主测试 | 以两个并存域验证各自成员、内存与代次，隔离失败与乱序重建 |

### 第三阶段落地与证据边界

**M8**　[内核 PCI 配置](../../krnl/devices/pci/config.hpp) 和 [DMA 服务](../../krnl/devices/pci/dma.hpp) 持有物理操作。Host Glue 从平台 BDF 和 DMA 探测生成 `has_iommu` 快照。HV 不再转发 PCI 操作。逐设备准入仍在内核和 VMM。

**M9**　[生产装配](../../krnl/hv_host_mach.cpp) 在初始化域时绑定 `memmgr::policy(1)`，随后分别授权低端 RAM、高端 RAM、固件和变量区。固件为 RX，其余为 RWX，均为 WB。陷入式 BAR 没有对应的直通 HPA。管理方串行修改授权表，分配器保证在授权存续期间页数组不可变，且独占分配没有物理别名。管理回调属于可信边界。

[授权表](../vmm/memmgr.hpp) 支持 64 个分配槽和 128 个映射区间。每个活动域使用独立代次。连续范围核对起始地址及长度，散页用 GPA 偏移索引。`share` 只允许从原始所有者派生权限子集并沿用缓存类型。`prot` 和 `retype` 在修改前核对全部原映射。首个页面即被拒绝时可重新申请，已有部分页面写入时必须关闭视图清理。撤销按域执行，解除单个映射不会立即归还页面。只有所有相关域释放根后，分配才可进入回收或隔离重试。

**M10–M11**　[单次进入状态](../hv/vmx/entry_state.hpp) 管理事件预检、MSR 和 XSTATE 的借用与回滚。硬件 MSR 列表每次刷新六项宿主值，宿主恢复失败会锁定隔离。[嵌套执行](../hv/vmx/vp_nested.cpp) 在控制字段读取或事件准备失败时要求重新同步，未确认的 VMCS02 保留原核和背页。反射按控制位恢复 EFER、PAT 和段状态。EPT02 填充使用受限 WB 解析，接受架构允许的软件位、IPAT 和组合访问，并要求 EPT01 与 EPT12 权限同时满足。

**M12**　[双域测试](../tests/hvm_scalar_io.cpp) 用模拟 CPU 和实际受管 EPT 验证普通与 Nested 配置共存、同 GPA 不同 HPA、共享只读、错误散页、失效失败及 64 槽乱序回收。一个域关闭后另一个域继续执行。此测试不引入多 VM 管理接口。[长模式实验](../../experiments/m4-linux-kvm/run-long64.py) 在同一 QEMU/KVM 会话先后创建 Nested、普通和 Nested 来宾。两代 Linux KVM 均执行 L2 的两个 OUT 和 HLT，RIP 为 `18`，R8 和 RAX 为 `1234567800000042`（十六进制）。三代页数均回到 `0x107`。该实验验证串行重建，物理机与多域同时硬件执行仍需单独验收。

第三阶段验收于 2026-12-26 完成，基于 `5ca246fa` 的工作区变更，未暂存或提交。

| 证据层 | 本轮实际结果 |
|---|---|
| 结构与 freestanding | 公共头隔离、架构闭包、`git diff --check` 通过。变更涉及的内核、HV、VMM 和 VM 内存源文件在 O1/O2 下编译并 `ld -r`，无构造析构段和 C++ 运行库依赖 |
| 宿主软件 | [聚合测试](../../krnl/tests/linux_host_contracts.sh) 通过，含 ASan/UBSan、双域授权、VMX entry、Nested 生命周期、模拟 L2 turn、设备和管理回归。LSan 未单独验证 |
| 构建与 TCG | 普通、Nested、四核并行、runtime 并行 Nested、四核 Windows Nested debug、Runtime OFF 与 M2 OFF 共六组构建通过。smoke、完整 ring3、smp、smp-ipi 通过 |
| QEMU/KVM | 上述 Linux 长模式 L2 三代实验通过。四核 Windows 使用 `dev.sh --rebuild` 的普通与 Nested 配置，各两轮创建、运行、暂停、恢复及销毁通过，页数均回到 `0x411`。VMX、VMXON、VMCS 计数归零，EPT 与适配器释放标记均为 1。所有磁盘使用快照 |
| 物理硬件 | 未执行物理 VT-x、VT-d、PCI MSI/MSI-X 或 AMD SVM 验收。KVM 结果不等同于这些证据 |

本轮未做性能基准。每次进入刷新六项宿主 MSR 的开销尚未量化。多域共存采用模拟 CPU 验证，实际 L2 实验采用单核串行重建。

### 第四阶段迁移前核对（基线 `6237f720`）

| 已核对的入口 | 第四阶段所有权和验收条件 |
|---|---|
| M13 `hv_host_mach.cpp`、`hv_host_mem.cpp` 和 `hv_host_nested.cpp` | 现有运行时拥有启动来宾的设备、页表、入口帧和 Nested 背页。独立实验域单独持有 VM、域、入口帧和表页账本。共用 PMM、VMM 授权服务和已启用的 session，保持单 VM 管理 ABI |
| M14 `vmx/vp.cpp` 的 `bind_call_fn`、`msr_swap_call_fn` 与 `vmx/session.cpp` | 同核选择和清除由 session 使旧进入凭据失效。切换 MSR 列表须同步撤销旧地址、计数与缓存。验证同核交错进入、不同核并行执行和独立销毁 |
| M15 `domain::slat_view`、`krnl_broadcast_invept` 与 VMCS02 | 同 GPA 的私有页不能交叉访问。只允许显式共享。失效失败保留本域，另一域须能继续执行。`refill_ept02` 的临时 EPT01 视图只覆盖页表遍历，派生页继续存在时需要把对源根的保护延续到 `l2_ept02_slot::close` 完成 |
| M16 `hvm_scalar_io.cpp` 和 M4 长模式探针 | 宿主故障压力与 KVM 实际来宾分别验证，重复创建、销毁并核对最终回收，普通构建不带探针 |

### 第四阶段结果（M13–M16）

M13 把 Host Glue 的 EPT 表页账本移入每个根独立持有的 `stage2_pages`。释放失败的页仍由原账本持有。实验由 [M4 运行器](../../experiments/m4-linux-kvm/README.md#two-domain-vmx-acceptance) 的 `--domains` 显式启用。两个普通域各自使用 vCPU 0、私有物理页、入口帧和中断处理程序，仅共享一页显式授权的读写内存。主来宾保留原设备、Nested 回调与管理入口。用户态仍管理一台 VM，C ABI 不变。

M14 同核重新选择 VMCS 会撤销旧进入凭据。VP 绑定、进入、VMCS02 装配与恢复会在有当前地址回调时核对实际选择。自动与自定义 MSR 列表切换时清除旧宿主加载字段并重建缓存。EFER 回滚或无效背页归还失败时，原 VP 持有该核的清理计数。销毁其他域不能解除共享会话隔离。单域失效失败和整个 pCPU 会话隔离有不同的影响范围。

M15 EPT02 首次准备缓存派生叶项时为源 EPT01 另持一个读引用。该根暂时拒绝编辑，直到派生树完成失效及页面回收。反射退出本身不会释放引用。其他域的根可独立运行。该策略保守地锁定整个源根，未实现在线修改后增量重建派生页。每个 pCPU 仍只有一份 EPT02 所有权槽，本轮覆盖一个 Nested 域与普通域共存。

M16 在基线 `6237f720`（树 `6f09912f`）上得到以下结果。

| 证据层 | 结果 |
|---|---|
| 结构与 freestanding | 架构闭包、差异检查及内核 O1/O2 编译和 `ld -r` 通过，无构造析构段或 C++ 运行库依赖。六组运行时构建中仅显式实验构建有来宾探针符号，另通过 Runtime OFF 与 M2 OFF 组合 |
| 宿主软件 | [合约聚合](../../krnl/tests/linux_host_contracts.sh) 通过。[共享会话](../../hv/tests/session_sharing.sh) 用模拟特权操作验证 68 次成功进入、寄存器、MSR、切换失败和清理归属。[双域压力](../../hv/tests/domain_stress.sh) 完成 256 次交替重建及 17,410 次模拟 VM 步进，覆盖旧票据、同 HPA 重用、失效拒绝、隔离重试和满容量恢复。两项均用 ASan/UBSan，未单独验证 LSan |
| 软件虚拟化环境 | TCG 的 smoke、完整 ring3、smp、smp-ipi 通过。QEMU/KVM 最终两次双核实验共六代，每代 64 轮同核交替、64 轮普通域跨核握手、128 对 IRQ、8 次失效拒绝与恢复。随后普通域和 Linux 在 BSP 上轮换，三代 L2 活动期间切入次数均为 13、0、13。两代 Nested 均完成 OUT A、OUT B、HLT，RIP 为 `0x18`，R8 与 RAX 均为 `0x1234567800000042` |
| 软件环境回收 | 双核与单核 Linux 分别回到 `0x10a` 和 `0x107` 页。四核 Windows 普通与 Nested 配置各两代，完成暂停、恢复、销毁和重建，回到 `0x411` 页。VMX、VMXON、VMCS 计数归零，EPT 和适配器释放标记为 1。Windows 只验证管理生命周期 |
| 物理硬件 | 未做裸机 VT-x、VT-d、PCI MSI/MSI-X 或 AMD SVM 验收。跨核握手验证来宾相互观察到进展，不计量吞吐或加速比 |

### 第五阶段迁移前核对（基线 `b685033a`）

| 入口 | 已确认的所有权与迁移目标 |
|---|---|
| `hv_host_runtime.hpp` 和 `hv_host_mem.cpp` | `guest_pages` 是静态数组，记录区间的元数据属于当前实例。两者必须同时按槽隔离。每个实例单独持有 VMM、Machine、domain、时钟、原生帧、设备和回收进度 |
| `hv_host_mach.cpp` 和 `hv_host_smp.cpp` | BSP 拥有 VMX 会话组、拓扑和 AP worker。两槽共用一次启用与末次关闭。不同核使用各自的执行上下文，AP 退役前禁止切换或重用其槽 |
| `hv_host_nested.cpp` 和 `hv_host_pci_vtd.cpp` | VMCS02 借用记录需同时区分实例与 vCPU。物理设备、主盘、显示与输入仅授权主槽。次槽以独立镜像和虚拟设备运行 |
| `vmm.cpp`、管理入口与 M4 探针 | 保留原单槽配置，显式选择双槽配置。VMM 分发带代次的句柄，串行管理，独立清理。M4 探针继续作为独立实验，未打开的域不参与回收 |

### 第五阶段交付范围（M17–M20）

`--multi-vm` 启用两个固定槽，每槽一个 vCPU。默认构建仍使用单槽。管理入口见[句柄与回收协议](phase5-vmm.md)、[次槽磁盘](phase5-disk.md)、[串口命令](phase5-ui.md)和[组合验收](../../experiments/m5-multi-vm/README.md)。

* M17 每槽独立持有 Machine、VMM、域、页数组、EPT、设备、串口、虚拟时钟和清理进度。PMM、VMX 会话组和 AP 属于主机。拓扑与时间参考仍放在主槽的常驻存储中，销毁主来宾不会关闭这些服务。
* M18 BSP 串行接收命令。代次分区防止跨槽误用，失败保留对应槽的释放记录。次槽清理失败时保留共享会话，排空后允许重试。
* M19 单核每轮交替先后，双核固定 A 在 BSP、B 在 AP。B 独自运行也沿用 AP。超时后先排空工作线程，再读结果或复用参数。次槽只使用虚拟设备和独立写入区，主槽独占宿主显示、物理输入和直通设备。两台来宾分别通过自己的虚拟时钟驱动固件计时器。
* M20 宿主故障注入覆盖迟到、错域、释放失败和重建。QEMU/KVM 验证同核、跨核、普通与嵌套配置、滚动替换和最终页数。当前未覆盖任意数量的 VM、多 vCPU 双槽、次槽 Nested 或裸机并行运行。

### 第六阶段交付范围（M21–M24）

`--vm-pool A,B,C --host-cpus N` 启用固定三槽池，C 为零时只开放 A/B。原单机与 `--multi-vm` 入口继续可用。第五阶段的资源位置和未覆盖项描述的是当时的基线。

* M21 [宿主资源](phase6-host.md)持有时基、拓扑和 AP。每个[管理槽](phase6-vmm.md)有自己的代次、域、设备和回收进度。B/C 从同一只读种子派生[独立写入区](phase6-disk.md)。
* M22 [调度器](phase6-scheduler.md)为每个运行槽分配一组物理核。互斥组分时轮换，互不重叠的组同时执行。VM 仍处理本机 HLT、时钟、IPI 和可运行 vCPU 选择。
* M23 普通 vCPU 只在轮次间[迁移](phase6-migration.md)。来源核清退 VMCS，目标核加载原页并恢复宿主状态。Nested 固定归属，失败后保留清理责任。
* M24 [串口协议](phase6-ui.md)和[整机验收](../../experiments/m6-smp/README.md)覆盖在线核数、Linux 交互、Nested 探针、滚动替换和页数。Windows 画面需要单独采集和检查。

## 9. 迁移顺序与验收

1. **先修复跨核生命周期**。对迟到的 AP、不同提交者同号请求、非零 pCPU 上的 VMCLEAR、AP 发起失效时的 BSP 覆盖、部分 session 打开后回滚失败分别注入故障。确认旧结果可领取、错误核记录不变、资源不会提前复用。
2. **收敛 domain 与 VP**。先迁移成员和执行准入，再迁移 VM 的选择及 IPI 策略。验证单核、并行、固定归属、迁移拒绝、嵌套排空和停止期间 I/O 只提交一次。
3. **收敛 SLAT**。验证不同域同 GPA 隔离、未授权映射拒绝、显式共享、旧代次拒绝、失效失败保留和乱序回收后的满容量重建。
4. **拆分设备职责并退役旧入口**。验证 BAR 恢复、DMA 撤销、IOTLB 超时、设备状态恢复及重试。确认生产调用者全部转移后更新依赖检查，禁止通过转发头恢复旧依赖。

第二阶段专项测试入口为 [CPU 与 Host Glue](../../krnl/tests/cpu_workers.sh) 和 [PCI 与 DMA](../../krnl/tests/pci_pt.sh)。验收报告分别列出三类证据。

| 证据 | 验证内容 |
|---|---|
| 结构与编译 | `git diff --check`、`sh hv/tests/arch_closure.sh`、内核 freestanding O1/O2 编译与部分链接，检查构造段和运行库依赖 |
| 软件与模拟 | `sh krnl/tests/linux_host_contracts.sh`、专项 ASan/UBSan 故障注入、CMake/GNU-EFI 构建矩阵、QEMU TCG smoke、Ring3 与 N18/N19。分别记录实际运行配置 |
| 物理硬件 | 分别记录 VT-x、Nested L2、VT-d DMA/IOTLB、PCI MSI/MSI-X 与 AMD SVM 的机器、配置和结果。构建、模拟或 KVM 结果不能替代物理硬件证据 |

相关资料见 [VM 设计](vm-design.md)、[内核 AP 所有权](kernel-ap-ownership.md)、[VMX 所有权](vmx-ownership.md) 和 [当前类图与执行路径](hv-classes.md)。旧资料中的类型名和路径用于追溯对应版本，HV 的目标边界以本文为准。
