# Syle HV

HV 负责 VMX、Guest 生命周期、vCPU、Guest 内存、虚拟设备和 nested VMX。`CMakeLists.txt` 与 `cmake/M2.cmake` 声明 HV 自己的源码和构建选项，生成 `syle_hv` 对象库并链接进 `krnl.elf`。正式固件入口已迁至 `hv/runtime/firmware_runtime.cpp`（组合 `hv/runtime/*.hpp`）；M2 不再覆盖 HV 源码。历史基础/APIC/时钟/IRQ observer 位于 `experiments/ovmf`，quiet observer 位于 `experiments/quiet`；N26 UC 与 N27–N30 注册缓存实验位于 `experiments/cache`。

## 状态归属

C++20 首版实施见 [C++20 架构与迁移边界](../hvpp/docs/cpp20.md)。
管理根、CPU 保存恢复、VMCS 生命周期、物理 CPU 绑定和固件内存生命周期已接入生产 C++ 实现；底层稳定 C bank 与汇编 ABI
继续保留，完整目标类定义和未迁移部分在该文档中分别列明。

| 对象 | 当前持有的状态 |
|---|---|
| `core/vmm.*` 的 `vmm`、`vm`、`hv` | 生产管理根、VM 状态、宿主资源与内存服务准入；`instance.c` 为兼容 C ABI |
| `cpu/hvcpu.*` 的 `hvcpu` | 对原稳定 `lvs_state` bank 执行 FX/MSR 保存、进入及 RAII 宿主恢复 |
| `mem/*` 的 `vmem`、`hvmem`、`mem_coord` | 固件内存准备/发布/关闭/热重启及 HV 所属关闭服务；不复制原页数组 |
| `core/firmware_vm.h` 的 `firmware_vm` | Guest 内存及分页策略、共享时间起点、部分共享设备、管理/控制台状态、BSP 与 AP vCPU、调度、nested 上下文 |
| `core/firmware_vcpu.h` 的执行对象 | native 寄存器与保存恢复、CPU 模式、LAPIC、固件 APIC/定时器交接、IRQ 会话/窗口、HLT/PAUSE 与事件提交 |
| `core/firmware_ap.h` 的 AP 对象 | VMCS 页面记录、执行对象、虚拟计时器与退出缓存 |
| `core/firmware_nested.h` 的 L1 上下文 | 虚拟 VMX 状态、parked VMCS、VMCS02、组合 EPT 及 L1 执行绑定 |
| `core/firmware_cpu.h` 的 CPU 会话 | 物理 CPU 的 native backend、操作表和 host context |
| `core/firmware_host_pool.h` 的宿主池 | BSP 会话、物理 AP 任务邮箱与会话、拓扑、宿主 APIC、跨 CPU 协调和计数 |

VM 的 `devices.ioapic` 持有 I/O 中断控制器及目标/投递字段，BSP/AP 的 EOI 和设备引脚操作使用同一对象，投递回调通过绑定的 VM 上下文选择目标 LAPIC；TPR shadow 页、映射及阈值归对应 vCPU 的 `tpr`，VMCS 脱离后才释放，失败保留供重试；绑定由 `arch/x86/vmx/tpr_shadow.h` 显式接收能力与操作回调，部分失败保留页面；原生分页启用标志也归各 vCPU，能力判断与 VMCS 更新由 `arch/x86/vmx/paging_controls.h` 接收显式策略和回调；中断路径接管标志、原生 PAUSE 策略和观察计数归 `VM.interrupts`，原 `windows_irq` 全局对象已移除。平台操作仍由运行器适配，正式后端仍限单 VM。

固件 PCI 轮询串口模型位于 `devices/pci_serial`，状态归 `VM.devices.console`，其配置、收发与失败状态参与管理快照；它与旧式 ISA UART 分别建模。

受限 PIC 掩码/初始化模型位于 devices/pic/masked，PIT 通道 0 位于 devices/pit/channel0；两者不含 CPU 提交实现。 PIT 通道 2 模型位于 `devices/pit/channel2`，端口 I/O 与旧式合成 RDTSC 适配位于 `vcpu/pit2_io`。设备使用完整 uint64 单调 PIT tick；`tick * 1000` 的溢出限制仅属于 RDTSC 适配。通道 2 仍限二进制 mode 0、低/高字节访问。纯 PIC 主控制器模型位于 `devices/pic/master.c/.h`，使用每实例 sources 配置（IRQ0/4，选配 IRQ3/5）与 pm04 接口，模型不再依赖 Guest OS 编译宏；票据注入适配暂由 `pic_master_04_glue` 和 `linux_pic04_runtime` 承接。PIC 路由切换与进入检查显式选择 VM；从 PIC/运行时/LAPIC 变更暂存，VMCS 写入成功后统一发布，写失败或重入锁存 route_failed 并禁止进入。旧式 I/O 分发显式接收 VM、宿主控制能力和路由 DB 策略，POST/空槽/UART/PIT/PIC 选择同一 VM 的设备与 BSP 寄存器；时钟同步显式选择 VM，IRQ 身份仍依赖运行器。初始化、周期推进和普通/字符串 UART 适配显式接收 VM，HPET 同步与旧式设备使用同一 VM。PIC/PIT/COM1 组合实现位于 platform/legacy_isa.c/.h，lpd_pic_access/lpd_pit_access/lpd_uart_access 提供不依赖 GPR/RIP/VMCS 的设备访问；vcpu/legacy_io.c/.h 独立承接端口执行适配，暂存设备域，通过共享提交函数在 RIP 写回成功后才发布状态和 AL；写回失败由执行/管理层锁存 VM 失败并禁止重入；平台接口不再声明 CPU 适配，底层 PIC/UART 设备头也不再传递执行声明；独立执行调用方显式包含 vcpu/pic_mask_io.h 或 vcpu/uart_runtime_io.h；PIC CPU 实现也已迁入 vcpu/pic_mask_io.c，纯模型无需链接执行适配。UART 设备模型和 IRQ 运行时位于 devices/uart/model 与 devices/uart/runtime，既有 linux_uart/lurt 符号保留；UART CPU 实现位于 vcpu/uart_model_io 与 vcpu/uart_runtime_io，设备 runtime 只处理收发/时钟/IRQ，并与执行层共用内部回调保护。UART 的读清除、发送、分数时钟与 IRQ 同步在暂存域内完成，退休前校验通过才允许 CPU 写回；旧式 PIC/PIT/UART 域与就绪标志归 `VM.devices.legacy/legacy_ready`，管理快照和重建清零覆盖它们。UART 回调绑定域自身，地址必须稳定；HPET 的 IOAPIC 与 PIC 路由从同一 VM 取得。PIT2 及首次初始化标志也归 VM 设备对象，BSP/AP 共用访问适配显式选取 VM。PIC 进入准备与退出结算显式接收 VM，IRQ5 收据统计随该对象快照与重建。PIC 注入运行状态、LINT0 接管标志和 VMCS 窗口归 `bsp.legacy_pic`，当前平台仍将共享 PIC 路由至 BSP；部分运行器适配仍待对象化。

PIC 路由切换显式接收 VM、宿主控制能力和 DB 拦截策略；更新 exception bitmap 时保留其他异常所有者的拦截位。设备与路由状态在 VMCS 写入成功后发布，读取重入、guard 丢失或写入失败锁存路由失败并阻止进入。该适配仍要求运行器选中所属 VMCS。

虚拟 PS/2 控制器由 `devices/ps2.h` 声明，状态归 `VM.devices.ps2`；复位仅作用于指定设备对象，管理快照包含该状态。AUX 命令和数据包处理位于 `devices/ps2_aux.h`，显式接收状态与运动样本。控制器端口逻辑位于 `devices/ps2_controller.h`，显式接收状态、时间及宿主/IRQ 回调；运行器保留退出验证和指令提交。输入轮询也由设备层处理，输出键盘/AUX 中断请求；运行器仅应用平台遮罩、路由 IRQ 和桥接物理端口。串口 REP OUTSB 的受限长模式实现由 BSP/AP 共用，不再以 Guest OS 宏决定可用性；适配显式选择 VM 内存和 UART，每次退出处理一个字节。物理 PS/2 输入通过固定的 `host_i8042.h` 接口，端口指令和等待由内核实现；写入在有界等待超时后返回失败且不输出，失败沿设备回调及管理菜单路径传播；此前已发出的命令不自动回滚。

固件 APIC 的 accessed/SVR dirty 一次性事务归对应 vCPU，管理快照覆盖其提交与失败记录。计划借用的退出和内存视图仅在同步 apply 期间有效；返回后不重新验证已消费计划，VMCS 清理前不重置。现有精确指令限制仍待用正式设备语义替代。

TPM absent 与 cache 的指令提交失败记录也归 vCPU，BSP 的 cache 单次尝试标志随其执行对象保存并纳入快照。cache 维护回调显式接收尝试标志，AP 继续采用原有每次调用独立的准入；这项策略差异和 Windows 的 barrier 路径仍待独立审查。

BSP 的旧式 #GP 注入记录归 `bsp.gp`，保存 pending、失败和提交保护；严格路径的 RIP/CR3 历史独立归 bsp.gp_history；严格固件、Windows 与 nested L1 的 #GP 注入共用受保护的 VMCS 提交；完成后的 VMCS 清除共用退出凭据、vectoring/interruption 检查及失败与重入保护；严格固件路径仍额外限制退出 reason，并对拒绝锁存失败。

虚拟微码签名刷新状态统一归各 vCPU 的 `microcode`；端口 0x80 POST 锁存器归 `VM.devices.post`，由 BSP/AP 共享，均参与管理快照。

调试模型归各 vCPU：`debug_read` 保留固定只读模型的准入/失败状态，`debug` 保存可写启动寄存器，native DR6 仍由原生入口 ABI 管理。两种模型尚未合并成完整的架构调试实现。

`VM.rom` 保存受限 ROM 观察模型的地址、阶段与一次性 dirty 事务，并参与管理快照。这仍是固定固件配置的历史模型，不能视为完整闪存设备或持久化实现。

VM 及 CPU 会话绑定后必须保持地址稳定，回调和 VMCS 相关记录引用这些对象。VM 保持在 BSS；安装后端后设置初始数量和指针，避免把整个大对象放进 ELF 的初始化数据段。

实际固件后端仍只允许一个 VM 执行。管理调用链已经显式传递 VM，部分设备和执行适配仍通过全局单 VM、BSP 会话及文本 include 共享状态。实例控制器的隔离测试不等于实际运行后端已经支持多个 VM。

## 生命周期与宿主边界

公共管理入口为 `include/syle/hv.h`。`hv_enable/hv_disable` 控制准入与排空，`hv_management_exit` 处理管理程序退出。后端可以延后注册；清理失败保留资源并进入 draining，不能重新 CREATE。当前约定是单管理 CPU、不可抢占调用。

VMX 层提供 `lvh_open_cpu`，可在没有 Guest 内存或 VMCS 时获取 VMXON 会话；之后通过固件或 Linux VMCS 绑定接口创建执行上下文。失败保留已分配页供显式关闭，正式实例资源回调已使用此入口。原生后端的宿主状态捕获已允许保留 VMXON 的空闲会话，但要求当前 VMCS 和全部活动 VMCS 记录均为空。

VM 鲜域初始化已不再直接清空宿主 CPU 会话。实例获取时重置已关闭的 BSP，VM 创建保留该会话；会话清零会检查残留资源和恢复标志；AP 用显式 VMXE 修改标志驱动 CR4 恢复，成功关闭后才清空会话。

实例控制器支持独立的 `hv_instance_resources` 获取/释放回调：VM 销毁可保留实例资源，HV 停用先回收 VM 再释放实例资源。部分获取或释放失败保持 draining，显式重试清理；正式后端已注册 CPU 池回调：启用获取 BSP 与选定宿主 AP 会话，VM 创建/销毁只绑定/释放 VMCS，停用才关闭 CPU 并恢复 VMXE。VM 页数基线包含保留的 CPU 页，实例关闭另核对启用前基线。

内部注册入口 `hv_management_register` 只安装后端和资源回调，随后显式 `hv_enable` 才获取资源。启用失败保留已注册实例，使用 `hv_disable` 或 `hv_management_exit` 清理；退出清理成功后才永久撤销管理身份。正式固件安装使用 register；物理 AP 在管理地址空间准备期间上线，内核切换到管理页表/栈并安装用户异常入口后，才显式 enable 并进入管理程序。旧 `hv_management_bind` 继续提供无独立资源回调的注册并启用流程。

CPU 的 VMXON 与 VMCS 已有独立资源记录。`lvh_release_vmcs` 在清除 VMCS、失效 EPT 后释放主 VMCS 页，保留 VMXON；随后 close 可以停用 CPU 并释放 VMXON 页。`lvh_rebind_vmcs`/`fwh_rebind_vmcs` 可在同一固定 CPU 上分配并初始化新的主 VMCS，失败保留资源供显式清理。正式管理后端已使用这一分离流程，宿主模型与构建验证通过；真实硬件循环启停、跨 CPU 迁移及物理 AP 下线仍未验证或实现。

VMX 能力探测、宿主状态、控制页格式及释放机制由 `arch/x86/vmx/host.c` 实现。`linux_vcpu_host.c` 与 `firmware_vcpu_host.c` 保留装载方式各自的 Guest 计划和内存所有权适配，共享同一硬件控制实现。

共享能力/字段计划位于 `arch/x86/vmx/field_plan.h`，宿主上下文与资源操作位于 `arch/x86/vmx/host.h`，内存回调位于 `memory/ops.h`。VMX 层和固件 VMCS 适配不再通过头文件导入 Linux Guest 装载接口；`tests/vmx_headers.sh` 检查这一依赖边界。

内核提供以下公开服务，具体约束以头文件为准：

- `host_memory.h`：分配、映射和权限；仍有 BSP/中断关闭等限制。
- `host_log.h`、`host_interrupt.h`、`host_cpu.h`：日志、原始中断入口安装、当前 AP 的 native 异常恢复槽。
- `host_debug.h`：同步暂停调试、单次暂停期间的只读 Guest 检查回调及调试触发条件；不暴露内核异常帧。
- `host_block.h`：同步块读写、flush、独占批量缓冲及绑定/关闭契约；类型暂保留 vrw 前缀。关闭失败保留绑定，成功后清空；驱动长期缓存仍归内核持有。
- `host_context.h`：管理操作的宿主页表和段选择子切换。
- `host_smp_boot.h`、`host_ap.h`：物理拓扑准入、APIC、AP 启动、稳定栈、异常记录与上线状态。

物理 AP 初始化归内核，HV 保留虚拟化任务邮箱和 IPI 回调。AP 服务目前是一次性启动组，启动失败不提供 AP 已停止的凭据；尚无 AP 下线、栈回收和复用协议。物理设备、调试、时钟等依赖还需继续审查。

虚拟 virtio 块设备的只读/可写队列、PCI 寄存器模型和 Guest RAM 适配位于 `devices/virtio_blk`，由 HV 源集编译。ATA/xHCI 和 USB 写窗口仍在内核，由 host_block_bind/close 负责驱动选择与关闭；VM 持有完整绑定，初始化和关闭显式选取 VM；早期探测通过 host_block_take 检查静止状态后整体转交并清空源，初始化失败保留已接管绑定供清理。延迟任务通过 host_block_service 提交回调及 VM 上下文，随后以 NULL/NULL 继续；上下文跨挂起保留至完成，按绑定的执行能力启用；任务完成与 I/O 成功分别表达，挂起期间禁止关闭。devices/virtio_blk/work 实现任务提交、继续与单次工作流程，运行器提供日志、时钟和 IRQ 回调。VM.devices.block_work 持有检查点、关机屏障、任务活动、失败记录及磁盘累计/最大诊断耗时；service/drain 显式接收 VM，管理快照及重建覆盖该状态，创建前拒绝残留在途任务。同步磁盘 I/O 也显式选取 VM 的 BAR、PCI 地址、冲突范围、排空与失败状态；独立 disk_access guard 防止回调重入后的暂存发布和失败重放；适配在副作用前检查 quiet retirement，并共用 RF/遮蔽/RIP 提交。磁盘完成 IRQ 显式选取同一 VM 的 PIC/IOAPIC，后者通过绑定上下文路由 LAPIC；其他性能跟踪和设备适配仍待进一步对象化。USB BOT 统计采样与格式化归宿主块服务，HV 只传入代次和采样时间。鼠标通过 host_pointer.h 提供按钮与相对位移，USB 报告解码归内核，虚拟 PS/2 转换归 HV。日志落盘通过 host_log 的正常/故障检查点，驱动失败详情通过 host_block 报告；运行器及其共享片段已无内核私有头文件引用。PCI 直通通过 host_block_boot_controller 获取原生启动存储控制器快照，保留宿主设备排除规则。HV 已无 xHCI 直接调用。

PCI 直通通过公开 host_dma.h 提交设备及 DMA 区间；内核 VT-d 不再导入 firmware_memory，由 HV 装配低端/高端 RAM 页数组。当前支持 8 GiB 以下、2 MiB 对齐的完整页表块，映射前检查区间与宿主页地址。VT-d 关闭超时会保留状态供重试，PCI 清理失败会阻止管理层释放 Guest 内存；页表分配由内核登记，确认硬件停止后按记录释放，释放失败保留剩余页面供重试。DMAR 作用域解析已归内核，VT-d 不再包含 HV 头文件。实际硬件 DMA 生命周期仍待验证。

## 事件与设备

clock_init 显式选择 VM，核对首个采样的 CPU/epoch，定时器初始化成功后才发布参考时间；PM 和虚拟 TSC 初始化使用同一 VM。host/reference_clock.c/.h 独立实现参考时钟采样及资源生命周期，通过操作接口访问宿主，不依赖 Guest OS 宏；运行器保留 CPUID/MSR 与参考页读取适配。host_pool.reference_clock 持有宿主参考页、后备绑定、序列及转换参数，采样通过 ctx 选择对象，后备样本核对 CPU/epoch 与时间单调性，序列确认核对前后顺序，失败保留输出与已发布参考时间；分配成功立即登记资源，attached/closing 区分解绑和页释放阶段；关闭期间禁止采样、序列复用和再启动。成功停止恢复后备源，失败保留剩余资源供重试。当前参考页仍按 VM 准备/释放时序租用。vm_clock_sync 显式更新所属 VM 的虚拟 TSC、固件定时器、IRQ 路由与 PM 时钟，失败也隔离该 VM；旧式 I/O 和管理运行循环已接入。宿主时钟源、VMCS 身份与观察器仍由运行器持有，未转换调用保留单 VM 包装入口。

runtime/firmware_exception.inc 集中运行器异常适配，已从磁盘观察代码分离；事件查询、进入检查、完成清除与严格注入显式接收 VM。VMCS 选择仍使用运行器上下文；vcpu/debug_pf.c/.h 独立实现调试 PF 配置、注入和完成，状态及接口使用 vcpu_debug_pf，正式源码集直接编译；debug PF 的 armed/pending/error 已归各 vCPU 的 debug_pf，控制与退出适配显式接收执行对象，暂停诊断展示仍归运行器。调试 PF 注入在全部 VMCS 写回成功后才发布错误码、pending 和 CR2，部分失败锁存 failed；已有 GP 占用时拒绝新的调试 PF。调试拦截 mask/match/bitmap 更新通过独立配置函数提交，armed 最后发布；只读失败可重试，部分写失败禁止再次进入。BSP/AP 共用调试 PF 进入字段校验，按所属 vCPU 的错误码检查注入记录，拒绝不匹配事件；BSP 同时排斥 GP/PF 双重所有权。BSP/AP 共用调试 PF 完成清除，部分失败保留 pending 并锁存 failed，禁止重放及再次进入。AP 的普通 #GP 也使用 execution.gp，独立 gp_pending 已删除；部分失败保留状态并禁止再次进入，pending 时不装配 LAPIC 事件。VMCS 事件字段写入与核对共用 arch/x86/vmx/event_fields.h，GP/PF 和 IRQ/NMI 模块保留各自事件准入和软件状态发布，均使用共享写入保护。vcpu/gp_event 提供共享 #GP 提交、进入字段校验与完成清除；BSP/AP 在 pending 时验证 entry info/error/length，拒绝被覆盖或不匹配的事件，不依赖固件内存接口。Windows 配置的 MSR/XSETBV/RDPMC 与 nested L1 未支持 MSR 路径共用显式接收 vCPU 的 firmware_inject_gp 适配，统一 pending、PIC inflight、IRQ window 和已有 entry event 排斥；调用点仍负责能力及运行状态准入。runtime/firmware_gp_policy 保留历史指令、IDT/栈和退出准入策略；执行对象分别持有通用 gp 事件状态与固件 gp_history，后者仅在成功注入后追加，完成清除不修改历史。

platform/control.h 定义独立的平台控制模型，通过排空、flush、退休回调执行事务，不依赖 VMCS 或块设备类型。VM.platform_control 持有 CF9、CFB 锁存器与复位请求，BSP/AP 共用所属 VM 状态；管理暂停快照和重建覆盖该对象。复位请求与锁存器在排空、flush 和 RIP 写回成功后发布；部分失败或同步重入会锁存失败并禁止重放。平台适配使用受限 quiet 准入及共享 RF/遮蔽/RIP 退休提交。BSP 在 CPL/vectoring 校验后，将平台控制与磁盘 I/O 先分发给各自适配，再对其他访问应用旧门禁；排空显式选取 VM。完整调试交付及跨 CPU 串行化仍需继续收敛。

BSP/AP 共用 `vcpu/event_commit` 的 IRQ/NMI 提交规则。BSP 普通及连续进入、AP 准备路径统一校验本地 GP/调试 PF/LAPIC 收据最多一个所有者，拒绝 failed/busy 与非法保留向量；旧 PIC 按实际 armed/staged 事件与票据计入占用，空预约与窗口等待不计为注入；设备端票据验证仍由 PIC 模型负责。AP nested 寄存器快速路径统一检查 GP、调试 PF、IRQ/NMI 收据均为空且无 failed/busy，未完成收据交回普通协调路径；未保留的 LAPIC 到达状态仍由调度器轮询。nested LAPIC 选择保留待处理状态，写入 VMCS02 成功后才转交事件；完整 L2 进入凭据、vectoring 和退出事件提交仍需统一。

RTC/LVT 重复访问逻辑已经合并，BSP 的可编程 LAPIC 状态已收敛，PM 设备使用显式能力配置。受限固件设备模型、固定配置以及多处 Guest OS 条件分支仍然存在，后续需根据硬件语义逐项替换。设备副作用与 RIP/事件提交必须保留失败和重试约束。

HPET 寄存器模型已位于 `devices/hpet`，由 VM 持有。IRQ 交付失败保留 pending 并禁止重发；MMIO 访问暂存寄存器变化，原生路径完成指令提交、nested 路径另完成重入事件处理后才发布。部分 VMCS 写入失败不能回滚，访问 guard 会锁存失败并禁止重试。原生与 nested HPET 指令提交共用 VMX 退休函数，按 RF、单指令遮蔽、RIP 顺序写入并保留 NMI 遮蔽。它仍是受限 HPET 配置，尚未代表所有设备已经统一事务接口。

缓存维护的严格事务与 Windows/L2 适配共用失败和重入保护：副作用后的提交失败禁止重放，L2 失败记录保留在 L1 执行上下文中并参与管理快照，不随单次进入或虚拟 VMCLEAR 清零。维护策略、RF/中断遮蔽处理和采样规则仍有旧配置差异，尚未统一为完整缓存域契约。

## 分页能力与指令提交

VMX 的 retire.h 提供共享退休提交及 vmx_capture_quiet_retirement 采集。后者明确限制调试和待交付事件状态，当前用于缓存维护、平台控制与同步磁盘 I/O 路径；其他指令需要按各自准入策略接入，不应隐式继承这一受限策略。

磁盘 I/O 与 UART REP OUTSB 通过 vm_instruction_fetch 从传入 VM 的内存读取指令字节，和数据/设备归属一致；未转换调用仍通过单 VM 包装器，VMCS 选择继续由运行器保证。

标量 IN/OUT 字节与 VMX qualification 的匹配位于 `arch/x86/vmx/io_instruction.h`，设备和运行器直接调用架构接口，fw_cfg 不再为此依赖 PM 模型。

VM 在内存准备成功后绑定普通访问和 AP 启动两份分页策略。临时访问上下文继承这些策略，必要时可由可信宿主显式覆盖；部分回收保留绑定，完全释放后清除。模式验证位于 `arch/x86/paging_mode.h`，代码段判断位于 `arch/x86/code_segment.h`。页表遍历共用权限计算与可选 nested 地址翻译，原生提交接口拒绝混入 nested 地址域。策略构造仍使用旧编译配置，尚未成为完整的 VM 能力协商。

实模式与保护模式 PAUSE 共用退休提交，部分写入失败或重入会锁存失败并拒绝重试。实模式验证已抽出 AP 片段，显式接收状态、内存和 VMCS 读写接口；其他指令退出路径仍需继续收拢。

## 验证与后续工作

宿主验证入口为 `krnl/tests/linux_host_contracts.sh`，现已包含固件内存、MMIO、PAUSE 和 TSC 脚本，另有 `hv/tests` 中的生命周期、事件和上下文测试。M2 默认、Windows 多 vCPU、runtime 多 vCPU及 nested 构建覆盖不同配置；这些检查不执行真实 VM-entry。

近期状态迁移和 VMCS 释放顺序尚无真实 Guest 启动证据。当前环境没有 `/dev/kvm`，QEMU TCG 报告不支持 VMX。早期基础镜像进入 Ring 3 并返回 KRNL.IDLE 的结果不能验证后续虚拟化修改。

下一阶段重点是独立 VMCS 绑定与 CPU 生命周期、剩余设备/执行回调对象化、完整 nested 事件提交和硬件运行回归。逐项迁移依据及各轮验证范围见 [重构进度](../docs/architecture/hv-refactor.md)，补丁来源见 [目录分析](../docs/architecture/krnl-audit.md)。

正式运行器的通用退出诊断按退出次数采样，采样标志归 VM；已移除依赖固定 OVMF 延迟循环地址和 Guest 寄存器含义的 PM-delay 探针。历史生成逻辑保留在 `../experiments/m2-snapshots/pm-delay-progress`，其他历史诊断仍在继续清理。

RTC 端口访问已移除自动 Guest 栈观察及固定 Shell 地址探针，诊断 VMREAD 失败不再通过该探针阻断 RTC 访问。历史片段位于 `../experiments/m2-snapshots/pm-delay-progress/rtc_probe.inc`；独立只读栈观察工具和测试仍保留。
