# vCPU 状态管理迁移

> 历史迁移记录。下文的源码路径、类型和测试结论对应当时的实现。现行代码见 [HV 类图](hv-classes.md) 与 [VM 设计](vm-design.md)。

## 目录与对象边界

`vm/` 只保留 VM 聚合对象；按生命周期对象分为两个目录：

- `vm/vcpu/`：`vcpu.hpp` 是逻辑 CPU 入口；状态视图、寄存器访问、事件、
  调试、PMU、MSR 与缓存指令事务是其内部协作模块。
- `vm/vmem/`：`vmem.hpp` 管理 Guest 地址空间，`mem_region.hpp` 描述映射区域；
  region 注册、权限和生命周期操作在同一目录。
- `hv/`：`hvcpu`、原生 VM-entry 和 EPT 是硬件后端，不下放到 VM 逻辑层。

缓存指令事务属于每个 vCPU 的指令提交过程，因此放在 `vcpu/`；它所需的
缓存域独占证明仍由调用方提供，不能把它当作 vmem 的映射操作。

## 对象与状态来源

`vcpu` 内嵌真正的 `cpu_state`，它拥有 Guest 寄存器镜像、扩展状态镜像和待提交
修改。`hvcpu` 负责把这些修改同步到当前执行载体；`cpu_entry_state` 只检查外部
事件记录、原生入口和调试事务的准入条件，原 `cpu_state_view` 已移除。

状态接口覆盖 GPR、RIP/RFLAGS、CR0/CR2/CR3/CR4/EFER、八组段状态、GDTR/IDTR、
DR0–DR3/DR6/DR7/DEBUGCTL、PAT、SYSENTER、六个软件 MSR，以及 Guest activity、
interruptibility 和 pending-debug。现有 XSAVE 配置下还包括 XCR0 与两计数器 PMU。
不受当前构建/后端支持的字段返回失败，不伪造其值，也不新增 Guest CPUID 能力。

`cpu_state::read()` 对未修改的字段直接读取后端，`stage()` 保存待提交修改；
`read_extended()` / `stage_extended()` 对应现有 FX/XSAVE 与软件 MSR 镜像。
逐项 MSR 写入与完整扩展镜像写入按调用顺序覆盖，最后一次修改生效。
暂存不是事务回滚接口；调用方须先完成模式/能力策略检查。

原生汇编、AP 邮箱仍引用旧 VM 装配中的稳定执行存储，VMCS 仍承载硬件状态。
这次建立的是逻辑状态所有权和同步接口，尚未将这些执行存储的物理分配迁入 `vcpu`。
宿主恢复镜像、VM-entry 收据、调度状态不属于 Guest `cpu_state`。调用方必须固定
物理 CPU、选择对应 VMCS、排除并发与回调重入；持有对象指针不代表获得远端访问权。

| 状态或行为 | 归属与实现 |
|---|---|
| Guest FX/XSAVE、六个软件切换 MSR、宿主恢复记录 | `vm/vcpu/state.h`；`hv/hvcpu.cpp` 负责保存、进入、捕获和恢复 |
| GPR、CR2、DR6、resume、入口结果、GDTR/IDTR 恢复、故障槽 | `hv/cpu_native.h/.cpp` 和 `hv/cpu_entry.S`；汇编布局由编译期偏移断言保护 |
| Intel GPR 编号与原生数组转换、VMCS RSP 访问 | `vm/vcpu/state.h` 的 `cpu_registers`，实现在 `vm/vcpu/state.cpp` |
| CR0/CR3/CR4/EFER 读取影子 | `vm/vcpu/state.h` 的 `cpu_control_state`；`hv/hvcpu.cpp` 提交硬件固定位、影子及 IA32e 控制（保留 `cpu_control_commit` C 入口） |
| VMCS 中的 RIP/RFLAGS、段状态、EFER/PAT、SYSENTER、DR7 等 | `cpu_state` 暂存修改；`hvcpu` 与硬件 VMCS 同步，原初始化流程继续使用 `vmx_native`/`vmx_session` |
| VMX MSR-list 切换 | `hvcpu::set_msr_swap_list()`（`vmx::backend`）；旧 `hvcpu::run_list()` / `syle_hvcpu_run_list` / `syle_msr_list_run_cpu` 已于 M12 Phase C1 退役 |
| 可写调试寄存器软件 bank | `vm/vcpu/ext/debug.h/.cpp`，保留当前受限断点策略与失败锁存 |
| 两个虚拟 PMC、事件选择、溢出与 PMI 状态 | `vm/vcpu/ext/pmu.h/.cpp`；硬件计数器安装、恢复和增量计入在 `hv/cpu_native.cpp` |
| #GP、调试器 #PF、IRQ/NMI 入口提交及完成收据 | `vm/vcpu/gp_event.*`、`debug_pf.*`、`events.*`；硬件字段事务在 `hv/abi/event_fields.h` |

原 `linux_vcpu_state.*`、`linux_vcpu_native.*`、`firmware_native_pmu.inc`、
`firmware_boot_debug.*`、`guest_pmu.h` 及三个已迁移的 `hv/vcpu/` 事件模块已删除。
不保留同名兼容头或 C 转发源；旧符号名继续作为语言/汇编 ABI，由 C++ 实现。

## 生产调用链

BSP/AP 同时绑定 `cpu_arch_backend`：VMCS 访问器、硬件 CR 固定位、模式状态和
VMCS 身份校验。页地址在 AP 分配前可为零，此时状态接口不可访问。
生产身份校验通过 VMPTRST 验证当前确为该 CPU 的 VMCS，因此 L2 VMCS 不会被
当作 L1 的状态。待提交修改绑定暂存时的身份，身份改变时禁止进入且保留失败证据。

`vcpu::run()` 先准入，再调用 `cpu_state::prepare()`，随后进入 `hvcpu`，最后
调用 `cpu_state::exited()`。CR0/CR3/CR4/EFER 一起提交，LMA 和 entry IA32e 联动；
部分写入或同步失败锁存失败并禁止继续进入。成功退出后，下一次读取从后端更新，
因此旧 C 退出处理器直接修改 GPR/VMCS/MSR 时也不会留下过期的干净缓存。
运行期间通过 `vcpu::state()` 获取状态以及通过已持有的状态指针读写均被拒绝。
普通入口和 Windows 外部 executor 共用这个顺序；软件-only 探针仍可独立运行。


BSP/AP 在原 `syle_vm_bind_cpu()` 后绑定完整状态引用。普通 `lvs_run()`、Windows executor
均先经过 `vcpu::run()`；其准入检查包括软件 bank、宿主恢复状态、EPT 就绪、原生入口
可用性、调试失败标记、事件失败标记和共享入口槽冲突。

运行器与 AP 快速路径的本地事件检查复用 `cpu_local_events_valid()`。PIC 路由票据和
LAPIC 设备队列由原设备适配器继续检查，不能把“本地状态有效”当作 IRQ 已经送达。

GPR 访问和 CR/EFER 模式提交也已从运行器委托到 C++。`fcm_write()` 仍是旧启动平台
的模式准入策略，不能把其 RAM 范围或特定启动限制混入通用硬件提交器。

## 失败和并发契约

- 调用方固定物理 CPU，选择正确 VMCS，并在整个操作期间排除进入、并发修改和回调重入。
  这些访问对象不替代调度器的锁或远端停止证明。
- CR/EFER 提交先验证硬件固定位，再依次更新实际寄存器、读取影子、EFER 和 entry IA32e。
  全部成功后才发布软件状态；结果区分提交前拒绝、提交成功和硬件部分修改。
  任何部分写入失败都必须停止，不能把旧软件状态当作回滚证据。
- 普通切换与 MSR-list 切换使用同一 Guest MSR bank。列表模式仅在真实 VM exit 后相信
  硬件已加载宿主 MSR；未进入或 Guest 捕获失败时执行完整恢复。
- MSR-list 的宿主缓存只在相同后端、相同非零 slice 内复用。分配/绑定方须证明该 slice
  内宿主 MSR 不变；新 slice 重新捕获。列表 MSR 编号及保留字段在使用前校验。
- Guest 保存失败使 `guest_valid=false`。宿主恢复失败保留 `host_dirty`、原后端和宿主
  镜像；只允许相同后端重试恢复，不能继续 Guest 或普通宿主流程。
- 调试与事件事务保留原来的 pending、busy、failed 规则。部分硬件提交失败不清除收据，
  也不允许重复注入。逻辑 CPU 的入口检查直接观察这些失败状态。

## 范围

这是现有受支持 vCPU 状态机制的代码迁移，不扩展对 Guest 暴露的 CPU 能力。
保留原 FXSAVE / x87+SSE XSAVE 构建配置、受限调试寄存器模型和两计数器 PMU；
未新增 AVX/AVX-512/AMX、完整硬件断点、嵌套 VMCS12/02 状态迁移或 vCPU 热迁移。

LAPIC/TPR 设备行为、固件计时交接、旧启动模式策略、诊断记录和 Nested 状态机仍在
各自模块。它们可以使用迁入后的状态 API，但不因此归入通用 `vcpu`。

## 验证

`hv/tests/cpu_state.sh` 在普通与 Windows 配置覆盖 GPR/RSP、CR/EFER 部分写入、MSR-list
捕获/恢复失败、错误后端恢复拒绝、状态绑定身份及统一入口门禁。
现有原生汇编探针、调试/事件/PMU 事务、CPU 绑定和内存生命周期测试继续使用生产实现。

验证结果：

- 宿主检查分段覆盖整套脚本：`/tmp/syle-cpustate-full-final.log` 记录的脚本第 111 行之前的检查
  通过；修复事件夹具的显式依赖后，从第 111 行续跑至末尾，
  `/tmp/syle-cpustate-tail.log` 退出 0。AP 与事件夹具的修正也分别验证通过。
- 最终 CR/EFER 结果分类及状态测试在两种 ABI 配置下再次通过：
  `/tmp/syle-cpustate-state-final.log`。
- default/windows/runtime/debug 四种最终 image 构建通过：
  `/tmp/syle-cpustate-checked-{default,windows,runtime,debug}.log`。
- 构建副本相关生产源与工作树一致；内核 ELF 无未定义符号、C++ 运行时依赖或全局动态构造。
- `git diff --check` 通过。旧 Make 实验入口仅更新源码路径与编译规则，未作为正式构建验收。

未执行真实 Guest VM-entry 或操作系统启动，未提交修改。

## MSR 退出处理迁移（2026-12-03）

GS_BASE 的指令建模与 VMCS 提交、SYSENTER CS/ESP/EIP，以及 FS_BASE、
KERNEL_GS_BASE、STAR/LSTAR/CSTAR/SFMASK 的处理已迁入 `hvpp/vm/`：
原先分散在 GS、SYSENTER 与 MSR bank 的实现现已合并到 `msr.cpp`，共享 `msr.h/.hpp`。
原 `hv/linux_*` 对应实现和头文件删除，生产调用方直接包含新模块头文件，
没有兼容目录或重复实现。保留 C 语言 ABI，供尚未迁移的运行器调用。

`msr_instruction` 对象统一封装 RDMSR/WRMSR 的 CPL、长度、RIP 检查和
ECX、EDX:EAX 解码。这些处理器不判断 Guest 操作系统，不访问宿主 MSR。
软件 MSR 仍使用 `cpu_state.h` 中的唯一 Guest bank；FS/GS/SYSENTER 使用
Guest VMCS。软件结果在 RIP 写入成功后发布；VMCS 写入失败可能已有部分
修改，调用方必须停止，不能恢复执行。

迁移保留现有指令配置：canonical48、CPL0、长度 2；MSR bank 还要求调用方
提供 Guest 已公开的 MSR/长模式及 SYSCALL 能力。STAR 低 32 位必须为零。
这些限制不是所有 x86 模式的完整 MSR 模型，不据此新增 Guest 能力。
EFER 的固定长模式准入策略、CR/CPUID 策略和总体 VM-exit 分发仍待整理。
Nested VMCS 状态机、调度/远端协调与状态存储所有权迁移也未完成。

本阶段验证：`firmware_boot_cpu.sh`、`linux_guest_dispatch.sh`、
`linux_sysenter_dispatch.sh` 通过；MSR bank 在普通与 Windows ABI 下通过
宿主检查，覆盖能力/地址边界拒绝及提交失败。默认镜像和 Windows 四 vCPU、
host-parallel、Nested 配置构建通过，两份内核 ELF 均无未定义符号。
未执行真实 Guest 启动；旧 Make 实验入口只同步编译规则，未验证完整构建。

## 统一 Guest 状态接口验证（2026-12-03）

`hvpp/tests/cpu_architecture.cpp` 通过实际 `vcpu::run()` / `hvcpu` 路径验证：
暂存值与后端旧值隔离、GPR/RSP/RIP/段/描述符表/SYSENTER 提交、控制寄存器联动、
退出值与后续 C bank 修改的可见性、读取失败不修改输出、VMCS 身份变化时无写入、
部分提交失败后禁止重入、持有状态指针在执行回调中不能绕过门禁，以及
MSR 单项修改与 FX/MSR 整体镜像修改的顺序。Windows ABI 额外覆盖 XCR0、DR6、
PMU 字段和非法值拒绝；普通 ABI 拒绝未支持的字段。

`hv/tests/cpu_state.sh` 在两种 ABI 下运行旧状态机制测试与新增架构状态测试。
CPU 绑定和内存生命周期测试通过。默认与 Windows 四 vCPU / host-parallel / Nested
镜像构建通过，相关生产源与最终工作树一致，两份内核 ELF 均无未定义符号。
未执行真实 VM-entry 或 Guest 系统启动。

完整宿主回归 `krnl/tests/linux_host_contracts.sh` 最终退出 0：
`/tmp/syle-cpu-connected-contracts-final.log`。本次同时修正上轮迁移遗留的
`linux_vcpu_msr` 动态源码路径及根目录宿主夹具头文件引用。


## vCPU 文件收拢（2026-12-03）

- `state.h/.hpp/.cpp`：状态 ABI、寄存器访问、Guest 状态镜像及入口状态视图。
- `events.h/.cpp`：IRQ/NMI、GP、调试器 PF 的注入与完成事务。
- `msr.h/.hpp/.cpp`：MSR 指令解码与受支持 MSR 的处理。
- `ext/`：调试、PMU、缓存指令辅助实现。
- `vcpu.hpp`：保留此前修正的原子执行状态机。`failing` 表示失败已锁存但执行尚未返回，
  只有外层运行结束后才进入可清理的 `failed`。准入条件未满足仍允许重试。

目录整理没有引入新的 `vm.run()` 或对外退出事件接口；设备及旧运行器的边界未因此改变。

整理后完整宿主回归 `krnl/tests/linux_host_contracts.sh` 退出 0，日志为
`/tmp/syle-cleanup-contracts.log`。Windows 与 runtime 四 vCPU / host-parallel / Nested
镜像构建通过，最终生产源码与工作区一致，内核 ELF 无未定义符号。
旧 Make 实验入口同步了源码路径及合并对象规则，未验证完整构建；未执行真实 Guest 启动。
