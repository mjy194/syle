# C++20 渐进实施

> 历史迁移记录。下文的源码路径、类型和测试结论对应当时的实现。现行代码见 [HV 类图](hv-classes.md) 与 [VM 设计](vm-design.md)。

本版把 C++20 接入正式内核，并迁移管理状态机、CPU 保存恢复和固件内存生命周期。
目标模型为 `vmm / vm / hv`；完整目标接口保存在
[syle_cpp20_classes.hpp](syle_cpp20_classes.hpp)。目标头只作设计蓝图，不能与生产头一起包含。

## 已进入生产调用链的对象

| 对象 | 实现 | 当前责任 |
|---|---|---|
| `vmm` | `hvpp/vmm.hpp/.cpp` | 唯一管理根，拥有 `hv` 和 `vm`；准入、启停、代次和管理者撤销 |
| `vm` | `hvpp/vm/vm.hpp/.cpp` | Guest 创建、运行、暂停、销毁及失败后的排空状态机 |
| `hv` | `hvpp/hv/hv.hpp/.cpp` | 物理 CPU 池资源所有权；在 VM 排空后确认内存服务关闭，再释放 CPU 资源 |
| `hvcpu` | `hvpp/hv/hvcpu.hpp/.cpp` | 现有稳定执行 bank 的初始化、FX/MSR 保存、Guest 进入和宿主恢复 |
| `hvmem` | `hvpp/hv/hvmem.hpp`、`firmware.cpp` | 固件 RAM/EPT 原记录的打开、发布、关闭、部分失败保留和复用准入 |
| `vmem` | `hvpp/vm/vmem/vmem.hpp`、`firmware.cpp` | 与原 VM 身份绑定的固件布局准备、保留及热重启策略 |
| `hvmem`（含原 `mem_coord`） | `hvpp/hv/hvmem.hpp`、`firmware.cpp` | 向所属 HV 登记稳定内存服务，验证现有 CPU/Nested/DMA 关闭条件 |

公开 `hv_enable / hv_disable / hv_management_*` ABI 不变。正式调用链现在是：

1. `syle_uefi_machine_install()` 注册原生后端。
2. `hv_management_*` 进入真正拥有状态的 C++ `vmm`。
3. `vmm` 通过 `vm` 执行原后端的 prepare/start/stop/release。
4. `fmg_prepare_runtime()` 的内存准备进入 `vmem / hvmem`；现有 `lvs_run()`
   进入 `hvcpu::run()`。
5. 关闭时先完成 VM 后端清理，再由 `hv` 验证内存服务已关闭，最后归还物理 CPU 池。

`hv/guest_control.c` 保留为窄 C ABI 转发层；`hv/core/instance.c` 已移除，实例生命周期由 `hvpp/vmm.cpp` 承载。
原 CPU 状态 C 转发源已移除，其 ABI 由 `hvpp/vm/vcpu/state.cpp` 实现。旧 C 控制记录现在由 `compat/legacy_bridge.cpp` 独立处理；`hv/vm/vmm` 的引用视图和 legacy 方法已移除。桥接实现与对象实现各自维护生命周期逻辑，后续改动需要同时验证两条路径。
现有汇编、内核入口和设备适配继续使用原 ABI。

## 命名与语言子集

- 核心短名为 `vcpu / vmem / hvcpu / hvmem`，多词用 `snake_case`。
- 新 C++ 数据成员统一 `_name`，包括内部 struct；函数、参数、命名空间变量不加前缀。
- 使用 `cfg / req / insn / seq / gen / dev / txn` 等明确简写；保留时间、容量和编码单位。
- 基础类、组合、简单模板、显式状态、RAII；禁止复制或移动持有原址依赖的对象。
- freestanding C++20，关闭异常和 RTTI。无需普通堆、虚继承或动态 STL 容器。
- 迁移期既有 C record 的字段、符号和汇编布局保留原名；新类型不通过宏批量重写旧状态。

## RAII 与失败保留

### 管理根

`vmm`、`hv`、`vm` 的析构检查真实关闭状态。未完成 `shutdown()` 的管理根在生产态
fail-stop，不能依赖 release 构建中消失的 `assert`。管理者身份只在完整关闭后撤销。
回调中的同步重入继续返回原有 busy 错误，软件 busy/transitioning 标志由小型作用域 guard 复位。

生产管理根放在 `constinit` 全零 raw storage 中，首次调用显式 placement 构造。
构造后地址不变；不产生全局构造函数、全局析构注册或函数静态初始化 guard。

### CPU 宿主恢复

`hvcpu` 暂时是对原 `lvs_state` 的访问对象；硬件、汇编和 AP 邮箱引用的仍是原始稳定 bank，
不保存这个短期 C++ 访问对象的地址。

`host_scope` 在成功捕获宿主后保存回调副本，并在 Guest FX/MSR 加载、VM-entry 或 Guest
退出捕获任一失败时执行恢复。正常路径显式 `finish()`，恢复失败返回原有 `LVS_HOST_DIRTY`，
保留同一 bank 和 owner 回调，供已有停止/重试路径处理。未显式 finish 的作用域退出也必须
尝试恢复，无法恢复则 fail-stop。

此处没有把 `LVS_ENTRY_FAILED` 当作 Guest 已执行，也没有改变 Guest 捕获失败后禁入的规则。
Windows 扩展保存和 Nested 快速进入路径继续遵循原实现，本版不声称它们已全部迁入 `hvcpu`。

### 内存

大页数组、EPT 页、owned hash 和已有借用指针全部留在原 `firmware_vm.memory`。
C++ 内存组件由 VMM 的稳定对象槽持有，避免被 `fmg_fresh_domain()` 的 C 清零操作覆盖。
VMM 装配 `vmem -> ept`，由布局适配器保留 `hvmem` 页清单，并向自己的 HV 登记关闭约束；VM 借用已绑定的 `vmem`。
逻辑内存操作不调用 VMM/HV。C ABI 仍选择默认管理根作兼容寻址。

关闭的重要条件是：

- 在向设备、DMA、VMCS 等发布任何借用之前登记 published。
- 准备失败保留失败阶段；`fwm_prepare_backing()` 内部做过一次 unwind 不能证明全部页已释放。
- published 内存必须取得原生适配器对 CPU/Nested/设备状态的验证，才可调用最终释放。
- 释放失败保留原 HPA 和回调；只有底层 `fwm_release()` 完整成功才允许清零和复用。
- 所有改变生命周期的操作排斥同步回调重入；关闭证明回调不能递归释放同一 bank。
- Windows warm restart 有独立 retained 路径；保留 RAM/IOMMU 映射不等于设备已经停止 DMA。
- warm reset 部分失败转入 cold teardown；warm retain 后下一次 prepare 提前拒绝时，
  仍依据已登记的内存状态恢复清理所有权，避免软件 owned 标志清除后留下不可回收的 RAM。
- 内存服务未关闭时 `hv` 保留 draining 状态和物理 CPU 资源，不丢弃登记记录。

已有设备排空、DMA 解除、Nested 清理、AP/BSP VMCS 释放和 RAM 释放的先后关系继续有效。
析构或一个软件布尔值都不能充当硬件停止凭据。

## 构建

`cmake/Freestanding.cmake` 为 C 与 C++ 提供相同的机器 ABI、include 和公共定义。
M2 的 Windows、RAM 容量、runtime SMP、debug 等会影响结构布局的宏同时传入 C/C++。
C 启用 C11，C++ 启用 C++20，二者的语言选项分开配置。

静态内核仍使用明确的链接脚本和直接链接流程。`cmake/CheckFreestanding.cmake` 检查
最终 ELF 的未定义符号和启动代码不会执行的初始化/析构数组，避免编译通过却依赖
`libstdc++`、异常展开、静态 guard 或自动构造。

宿主测试使用 `tools/host_cc.py` 显式列出 C 和 C++ 源。它分别编译两种语言，并把原 profile、
sanitizer 和 ABI 参数传给 C++，最终仍使用 C 编译器驱动链接；不会自动补入 `libstdc++`。
正式生产源由 CMake 显式声明，不依赖测试 helper。

## 验证入口

```sh
sh hv/tests/instance.sh
sh krnl/tests/guest_control.sh
sh hv/tests/firmware_install.sh
sh hv/tests/memory_lifecycle.sh
SYLE_MEMORY_TEST_PROFILE=windows sh hv/tests/memory_lifecycle.sh
sh hv/tests/firmware_memory_owner.sh
sh cmake/tests/freestanding.sh
EFI_PREFIX=/path/to/gnu-efi/prefix sh krnl/tests/linux_host_contracts.sh
```

CPU 仍使用原有 29 个故障注入点、身份校验、恢复重试、Native FX 往返和分发测试。
新增管理测试覆盖 HV 服务排空的顺序/失败保留及实际 C++ 管理根析构的 fail-stop。
内存测试使用真实 C allocator/固件内存实现，覆盖部分释放、重入拒绝、关闭后复用及
Windows 原址 warm reset。构建测试同时检查合法 C++ 链接和拒绝动态全局初始化。
`firmware_memory_owner.sh` 提取实际生产 `fmg_prepare/fmg_release` 编译测试，覆盖 warm
handoff 后的代次耗尽、DMA/RAM 关闭失败重试以及 warm reset 部分失败后的 cold 清理。
三项新增内存测试也已加入完整 `linux_host_contracts.sh` 入口。

完整镜像构建、宿主契约和真实 Guest 启动是不同证据。构建和宿主模型不能证明硬件
VM-entry、Windows/Linux 完整启动或跨核缓存一致性。

### 本次实施的验证记录

| 验证 | 结果 |
|---|---|
| Base CMake `image` | 构建通过 |
| M2 默认配置 | 构建通过 |
| M2 `--windows --memory-mib 4096 --vcpus 4 --host-parallel --nested` | 构建通过 |
| M2 `--runtime-vcpus --host-cpus 4 --nested` | 构建通过 |
| M2 `--kernel-debug --vcpus 2 --host-parallel --nested` | 构建通过 |
| 历史 Make 基础内核及两个 hvcpu 目标 | 构建通过 |
| `cmake/tests/freestanding.sh` | 合法链接通过，动态全局初始化负例被拒绝 |
| 完整既有 `linux_host_contracts.sh` | 退出 0；补入的三项内存测试随后分别验证通过 |
| Windows boot CPU、Guest dispatch、virtio session authority 定向回归 | 通过 |

四组 M2 使用最终生产源重编，并核对改动生产文件与工作树一致。最终内核没有未定义
符号或自动初始化/析构数组。每组从真实编译命令检查五对 C/C++ 源的宏、include 和机器
选项，并对 `lvs_state`、`firmware_memory` 的 28 项大小、对齐、偏移与容量值进行 C/C++
比对，结果一致。本轮未执行真实 Guest VM-entry 或完整操作系统启动验收。

## 目标接口中尚未实施的部分

本版已有生产 C++ 状态机和资源入口，但不是全部蓝图的一次性重写：

- 逻辑 `vcpu`、`vdevs`、`vclock` 的完整组合、全部 VMX bank 所有权仍需从 C record 逐步迁移。
- 通用 `owner<T>`、稳定退休表和 `reap()` 诊断尚不能替换所有旧资源路径。
- `hvcpu::prepare_insn / retire_insn / complete_insn` 与异步 `run_slot` 的完整目标 API
  尚未接管所有执行路径；现有 `retire.h`、设备 stage/commit/poison 及事件证据契约继续执行。
- `mem_coord` 本版协调关闭准入，不实现新的任意 GPA 布局或 live WB/UC/WT 转换。
  `typed_root_*` 和原有跨核缓存维护状态机继续保留，不能由关闭检查推导全域失效已完成。
- 正式后端仍限一个 VM，物理核 owner 映射和当前功能 profile 不扩展。

实施核对还修正了蓝图中的物理核占用假设：当前 SMP 调度允许多个 Guest vCPU 串行使用
同一个固定宿主 CPU。后续 `pcpu` 应排他管理一次实际执行、VMCS 选择和邮箱操作，不能
因为存在多个存活 `hvcpu` 就拒绝原先支持的配置。


## VMM 装配与直接组件绑定

生产 `vmm` 持有 `hv`、`vm` 和稳定的内存组件存储。`bind_memory` 负责校验原 C bank 身份、构造 `mem_coord/hvmem/vmem`、向所属 HV 登记关闭服务并绑定 VM。移除独立的全局 `active_binding`，不同 VMM 可持有各自的绑定。正式固件运行器仍是单 VM，不能据此宣称已经支持同时运行多个 Guest。

VM 不保存 VMM/HV 反向引用；`vm::memory()` 返回已绑定的逻辑内存，操作直接到达 `hvmem`。CPU 原有 `hvcpu::run` 也直接使用绑定的执行 bank/ops，本轮不重新实现 VMCS 和 CPU 调度。普通 `disable` 保留组件，允许重新启用；完整 `shutdown` 只有在 VM 清理、内存服务检查、宿主 CPU 释放全部成功后才解除 VM 绑定并析构组件。失败时保持对象地址、provider 身份和待清理资源。

目标蓝图同步去掉 VM 的 `vmm&/hv&` 和 vmem 的 `hv&`，硬件内存/CPU owner 由 VMM 创建后注入；逻辑对象不自行向 HV 请求资源。完整 vcpu/vdevs/vclock 及多 VM 执行仍是后续迁移内容。

验证增加两个独立 VMM 的真实内存组件：直接经 VM 调用内存准备，部分分配/释放失败后保留一个根的绑定，另一个根可正常关闭；完成清理后原根可重新装配不同 bank。普通与 Windows 内存生命周期、现有管理测试通过；四种 M2 构建通过（/tmp/syle-vmm-bindings-20261202-{default,win,runtime,debug}.log）。完整宿主套件退出码 0（/tmp/syle-vmm-bindings-20261202-full.log），本轮未执行真实 Guest 启动。

装配方法与旧 C ABI 寻址放在 `core/vmm_memory.cpp`，`mem/firmware.cpp` 仅实现内存组件行为，不包含 VMM 或默认管理根。文件分离后的管理、普通/Windows 内存测试通过；default/win/runtime/debug 四种构建退出码均为 0，日志 /tmp/syle-vmm-assembly-20261202-{default,win,runtime,debug}.log。


## 对象目录框架

框架以 hvpp/README.md 的对象结构为准：VMM 与组件装配在顶层，Guest 逻辑在 vm/，硬件能力在 hv/，通用工具在 support/。不设置 core/cpu/mem 或 compat 层。

vmem 的行为独立编译为 vm/vmem/vmem.cpp；hv/hvmem.cpp 不再包含逻辑 vmem 头。VMM 持有稳定 memory_binding，VM 借用逻辑内存，逻辑内存直接使用硬件内存。现有 C/汇编接口保留模块边界；尚未迁移的 Guest CPU、设备、时钟不创建占位实现。

本轮不改变失败保留及关闭顺序。重新验证管理、普通/Windows 内存生命周期和四种 M2 构建，结果记录在本次工作报告；真实 Guest 启动仍未验证。


## vcpu → hvcpu 运行主线

VM 现在持有稳定的 vCPU 对象槽。VMM 在 BSP/AP 的 lvs_state 初始化后绑定，逻辑 vcpu 持有对应的 hvcpu 访问对象；旧 bank 的 execution 只用于直接找到该对象，不经管理根调度执行。普通 lvs_run 与 Windows MSR/E1 执行入口均进入逻辑准入，再通过 hvcpu 执行后端。普通软件切换仍使用同一 FX/MSR 保存恢复实现，Windows 硬件列表路径保留现有实现。未绑定的历史探针仍可用原始 CPU ABI。

逻辑 vcpu 提供 run/request_stop/resume/close。停止请求使用原子标志阻止后续进入，不伪造强制 VM exit；管理者仍必须通过现有宿主 CPU/退出机制等待当前运行完成。其他管理操作要求执行已排除，busy 标志不充当跨 CPU 锁。失败锁存后禁止恢复执行，宿主状态恢复仍可重试以完成清理。同步递归进入被拒绝并使该逻辑 CPU 失败。关闭要求没有运行、没有脏宿主状态且 bank 绑定匹配。

实际 VMCS/Nested/远端执行的清理证明继续来自现有 fmg_release：AP VMCS 清理后、清零 AP bank 之前解除逻辑绑定，BSP VMCS 释放后解除 BSP 绑定。VMM 停用 HV 前还检查没有剩余逻辑 CPU；任何关闭失败保留对象供清理重试。此轮没有把 VMXON、VMCS 页面本身移进 C++，也没有声称已经实现跨核迁移或完整 nested 对象。

新增 hv/tests/vcpu_binding.sh：覆盖两个管理根、重复/错误绑定、直接与 C ABI 执行、外部硬件切换入口、管理启停、运行中停止请求、宿主恢复失败保留、禁止重放、递归运行拒绝、关闭后重建。普通管理和内存适配测试通过；四种 M2 构建退出码 0，日志 /tmp/syle-vcpu-mainline-20261203-{default,windows,runtime,debug}.log。完整宿主回归退出码 0，日志 /tmp/syle-vcpu-mainline-20261203-full.log。随后收紧 STEP 准入：停止的 CPU 由显式 START 恢复，普通 STEP 不得清除停止请求，并增加对应管理测试。

STEP 准入修正后的 vcpu_binding、instance、guest_control 测试通过；同步最终 vm.cpp 到四个隔离构建目录后，image 目标全部退出 0，日志 /tmp/syle-vcpu-step-final-{default,windows,runtime,debug}.log。未执行真实硬件 VM-entry。


## VMCS 与物理 CPU 实现迁入 C++

`hv/arch/x86/vmx/host.c`、`hv/linux_vcpu_host.c`、`hv/firmware_vcpu_host.c`、
`hv/linux_vcpu_backend.c` 已移除。对应实现位于 `hvpp/hv/`：

- `hv/vmx/pcpu.cpp` 与 `hv/vmx/hw/vmx_ctx.hpp`：CPU VMXON/VMCS 生命周期、能力读取、区域初始化和 VMCS 字段编程；`vmx_session` 保存状态及生命周期依赖。
- `hv/vmx/pcpu.cpp`（原 `vmx_native.hpp` / `vmx_cpu_binding` 已内收为文件内静态实现，保留 `lvb_bind` / `lvb_bind_owned` / `lvb_is_owner` 等现行 C 入口）：实现物理 CPU 绑定、owner 检查及原生 VMX 指令与当前/已加载 VMCS 集合维护。
- `vmx_linux.cpp`、`vmx_firmware.cpp`：两个 Guest 初始化路径的控制页分配、别名隔离检查、初始 VMCS 编程与保留 CPU 后的重绑定。

CPU 与内存 C 入口保留原有符号并调用所属 C++ 实现。管理 C ABI 已按 strip-legacy 补丁集中到 `compat/legacy_bridge.*`。
`pcpu.cpp` 中的物理 CPU 绑定路径借用现有地址稳定的资源记录，不复制其状态，也不在析构时隐式释放。
页面或硬件操作失败仍显式保留所有权；关闭重试保留已完成的 VMCLEAR/INVEPT/VMXOFF 进度。
C/汇编 ABI 记录和固件运行器的装配、CPU pinning、远端/Nested 清理证明继续保留；
本次迁移不改变 `vcpu → hvcpu` 的运行关系，也未把这些记录的存储所有权重新放入 hvcpu。

正式 M2 源列表及 profile 编译选项指向新 C++ 源。宿主测试分别编译 C 与 C++，
以 C 链接驱动验证没有隐式 C++ 标准库依赖。旧 Make 实验入口同步源码规则，未作为正式构建验证。

验证：完整宿主合同测试退出 0（`/tmp/syle-cpp-vmx-full.log`）。
default/windows/runtime/debug 四个 M2 image 构建均退出 0
（`/tmp/syle-cpp-vmx-{default,windows,runtime,debug}-final.log`）。
另外通过 VMCS close barrier、分配角色、异常上下文 gate，以及 Windows MSR/PMU 测试。
Windows C++ 编译要求补全 PMU 聚合初始化；所有字段值保持不变。
未执行真实 Guest 启动或硬件 VM-entry。

补充 session close barrier 测试通过。`tests/virtio_ro/session_full_pinned.sh`
因默认外部输入目录 `/workspace/shared/clock-evidence/inputs/manifest.json` 不存在，
停在输入校验，未执行该项；不计入通过结果。


## VMCS 生命周期与启动布局解耦

上一轮的 `hv/vmx_linux.cpp` 与 `hv/vmx_firmware.cpp` 已撤销。
通用分配、初次绑定、保留 CPU 后重绑定、别名隔离及失败清理统一在
`hvpp/hv/vmx/pcpu.cpp`，不再包含 Linux 或固件内存/布局头文件。

`boot/linux.cpp` 与 `mach/firmware.cpp` 承担启动装配：提供 EPT 和页面归属查询，
在能力读取后生成初始字段计划。Linux 固定地址假设仅属于现有 direct64 加载器；
固件复位状态及 RAM/ROM 布局属于启动/虚拟平台输入。
硬件代码仅通过 `vmx_guest_binding` 接收这些输入，没有操作系统类型或布局分支。
接口为可信内部接口，回调同步执行且不得重入；字段计划必须对应传入 EPT，
页面清单和输入在调用期间保持稳定。VMX 页分配角色仍区分 VMXON 与 VMCS。

两种启动路径共享实际实现，并保留原有 C 符号供现有运行器调用。
此项未修改 Guest 地址布局、EFI 启动行为、跨核清理证明，亦未完成 vmem/hvmem
中固件内存 bank 的整体泛化。

新增 `hv/tests/vmx_binding.sh` 只链接通用 VMX C++ 实现，使用无 OS 的测试输入，
验证不同 RIP/EPT 的初次绑定和重绑定、释放失败重试、准备失败零分配、
分配别名在 map/zero 前隔离。头文件测试增加启动布局依赖隔离检查。

验证结果：完整宿主合同测试退出 0（`/tmp/syle-vmx-decouple-full.log`）；
default/windows/runtime/debug 四种 M2 image 构建退出 0
（`/tmp/syle-vmx-decouple-{default,windows,runtime,debug}.log`）。
VMCS close barrier、分配角色和 session close barrier 补充测试通过。
本轮未执行真实 Guest 或硬件 VM-entry；未提交修改。


## 固件运行器的通用能力提取

本次将页归属、物理页分配与映射、基础 EPT 叶项编码及缓存操作提交事务接入 C++，
原生产调用点复用这些实现。详见 [分析与验证清单](generic-extraction.md)。


## VM 内存区域与四级 EPT

新增 `mem_region`/`region_slot`，`vmem` 的区域路径绑定 EPT，提供区域注册、查询、
整区域保护和撤销，支持连续/分散宿主页与 trapped 后端。
`hv/ept.cpp` 接管四级硬件页表构造、查询、映射、撤销、保护、缓存类型及大页拆分。
旧固件 RAM/flash/MMIO 调用点改用同一页表实现，保留原资源清单和清理证明。
生命周期接口强制首次 publish、修改后的同步准入与关闭失效后回收。
详细资源契约及迁移边界见 [VM 内存区域与 EPT](ept-regions.md)。

## 默认地址空间与执行同步接入

默认 VM 已使用区域装配，旧 vmem 固件构造和准备接口移除。VMM 负责布局与后端组合，
vcpu 直接检查所绑定 vmem 的执行状态；现有运行器的修改、跨核失效、保留重启及关闭
接入同一 EPT 生命周期。区域、同步及剩余边界详见 [VM 内存区域与 EPT](ept-regions.md)。

完整宿主回归通过；失败状态汇总补充后，普通/Windows 内存生命周期及四种最终构建
再次通过，相关源码与工作树一致、内核 ELF 无未定义符号。尚未执行真实 Guest 启动。

## vCPU 状态管理迁入 C++

原生 GPR/CR2/DR6/XCR0/FX 切换、软件保存区域、硬件 MSR-list、调试、PMU 和本地事件
事务已迁入 `hvpp`。BSP/AP 逻辑 vCPU 绑定同一组状态引用，入口统一检查其有效性；
GPR 访问与 CR/EFER 硬件提交由 C++ 处理。没有新增第二份 Guest 寄存器镜像。

详见 [vCPU 状态管理](vcpu-state.md)；该文档明确区分现有能力迁移与扩展 CPU 能力、
运行中迁移或整机快照。旧固定平台策略和 Nested 状态机未混入通用实现。

### UEFI control and round seams

The kernel installs the UEFI backend through `syle_uefi_machine_install`.
The boot coordinator registers the management backend, CPU lanes, and bounded
VM run stages. VMM remains the sole public lifecycle owner; the boot coordinator
uses the legacy runtime's per-VM receipts for generation, pause and cleanup.
The runtime provider enters the legacy host context and supplies device and
hardware operations. Failed quiesce, flush or reap never discards ownership.

The VM round driver owns the stage order, AP budget and candidate mask, primary
routing, clock-burst budget, and exit completion. VMCS operations, AP entry,
physical IRQ/device work and diagnostics still execute through the C provider.
Neither seam depends on the legacy firmware VM layout or guest-OS macros.
