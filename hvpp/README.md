# HV C++ 对象框架

从 [公共接口](../include/hv/README.md)、[类图与执行路径](docs/hv-classes.md) 和 [HV 设计规范](docs/hv-design.md) 查阅当前实现。实际链接清单见 [CMakeLists.txt](CMakeLists.txt)。

| 入口 | 当前职责 |
|---|---|
| [vmm](vmm.cpp)、[vmm_memory](vmm_memory.cpp)、[资源管理器](vmm/) | 对外生命周期、宿主内存和设备资源仲裁、逻辑内存服务绑定 |
| [mach](mach/) 与 [内核桥接](../krnl/hv_host_mach.cpp) | 配置与装配通过回调连接到内核平台服务 |
| [vm](vm/vm.cpp)、[vcpu](vm/vcpu/vcpu.cpp)、[vmem](vm/vmem/vmem.cpp) | 来宾调度、退出与设备处理、GPA 区域和映射视图 |
| [hv](hv/hv.cpp)、[domain](hv/domain.cpp)、[slat](hv/slat.cpp) | 后端准入、硬件 VP 成员、二阶段根与可撤销视图 |
| [vmx](hv/vmx/)、[svm](hv/svm/) | Intel 的 [驻核会话](hv/vmx/session.cpp)、[VP](hv/vmx/vp.cpp)、[Nested](hv/vmx/vp_nested.cpp) 与 [EPT](hv/vmx/ept.cpp)。AMD 路径仍有限制，详见 [VMX 所有权](docs/vmx-ownership.md) |

<details>
<summary>早期实现记录。下文目录树、接口、测试命令及迁移结论仅用于追溯旧版本。</summary>

目录按对象职责划分。管理类只操作自身持有的状态；旧 C 管理入口和管理根装配集中在 `compat/legacy_bridge.*`。其他 C/汇编入口仍保留所属模块的 ABI。

```
hvpp/
├── vmm.hpp / vmm.cpp        管理根：拥有 HV、VM、memmgr、devmgr，协调启停和回收
├── vmm/                    VMM 物理内存策略（memmgr）与直通设备管理（devmgr）
├── vmm_memory.cpp          VMM 内存服务注册
├── vmm_cpu.cpp             VMM CPU 绑定与解除
├── vm/
│   ├── vm.hpp / vm.cpp     Guest 生命周期及已绑定组件
│   ├── vmem/               Guest 内存区域、映射及 EPT 协调
│   ├── vcpu/               CPU 状态、执行生命周期、入口事件及通用指令处理
│   ├── vclock.*            独立虚拟时钟对象
│   └── devices/            vdev、PIO 路由/提交事务与现有设备适配器
├── compat/                 管理、CPU、内存 C 入口与管理根装配
├── hv/
│   ├── hv_types.hpp        HV 公共值类型（status/vendor/caps/host_ops/regs/exit/pci）
│   ├── hv.hpp / hv.cpp     宿主虚拟化总控、lane 池、IOMMU 钩子与 make_cpu 工厂
│   ├── hvcpu.hpp / .cpp    统一 vCPU 执行接口、hvcpu_slot、CR/EFER 与 MSR-list 提交（保留 cpu_control_commit 等 C ABI）
│   ├── hvmem.hpp / .cpp    Stage-2 地址空间接口与物理内存生命周期/消费者释放协调
│   ├── hvdev.hpp / .cpp    直通物理 PCI 设备原语与 IOMMU 绑定
│   ├── backend/hv_backend.hpp 内部 hv_backend concept 与 hvcpu_impl<Backend> 模板
│   ├── abi/                CPU/退出/事件/嵌套等 C/汇编边界头，以及 syle::abi 下的 mmu.hpp / backend_ops.hpp
│   ├── host/               物理页（syle::host）、参考时钟、多核并发与 PCI 直通底层原语
│   ├── vmx/                Intel VT-x 私有执行实现（vcpu、pcpu、nested、ept；backend 仅适配通用模板）
│   └── svm/                AMD SVM/NPT/Nested（syle::svm::backend/nested_engine、vmcb.h）
├── mach/                   UEFI 机器装配，不属于硬件虚拟化层
│   ├── mach.hpp/.cpp       四层显式机器装配器（构建/复位/DMA 优先拆除）
│   ├── firmware_mem_binding.hpp/.cpp  机器层固件内存与 EPT/vmem 装配（原 memory_binding 归位）
│   ├── firmware.cpp        固件复位状态及虚拟平台内存清单适配
│   ├── umach.hpp/.cpp      公开的 UEFI 机器接口
│   └── mach_mem.hpp/.cpp   私有内存生命周期适配（保留既有 C ABI）
├── support/                busy_scope、稳定对象存储
├── tests/                  C++ 测试源码
└── docs/                   方案和目标接口
```

## 固定关系

- VMM 拥有 HV 和 VM，负责申请、装配、绑定、完整关闭后的对象销毁。
- VM 没有 VMM/HV 反向引用，直接使用绑定组件。组件内部不访问默认管理根。
- vmem 直接使用绑定的 EPT；布局适配器保留原物理页清单。硬件实现不反向引用逻辑 vmem。
- HV 生命周期覆盖所有借用硬件能力的对象。关闭失败保留原址、资源和绑定；禁止通过析构丢弃资源。
- 普通 disable 保留组件，支持再次 enable；完整 shutdown 成功后才解除绑定和销毁组件。
- 对象由稳定存储原位构造，禁止复制或移动；不会引入全局动态构造或隐式堆分配。

`vcpu → hvcpu` 已接入现有 BSP/AP bank 的运行入口；VMCS 分配、解绑、释放与物理 CPU 绑定实现已迁入本目录的 C++ 后端；资源记录仍保持既有 C ABI 布局，运行器继续负责装配和跨核清理证明。VM 已拥有虚拟时钟、有类型的设备集合及 PIC/PIT/HPET/legacy ISA 状态；其他虚拟平台设备仍在后续收敛范围内。正式后端仍为单 VM；两个管理根的对象隔离测试不代表支持并行运行多个 Guest。

## 启动与硬件边界

VMX 的四个实现类留在 HV 内部：

- `vmx::vcpu` 是每个通用 `hvcpu` 的 Intel 执行部件，负责寄存器、VMCS01、运行和退出。
- `vmx::pcpu` 管驻留物理核的原生状态、VMXON 生命周期、当前 VMCS 的切换和硬件进入。旧 C 控制入口使用同一实现，汇编保存区布局不变。
- `vmx::vcpu` 的私有 `nested_ctx` 保留 VMCS12、VMCS02、EPT02 和待提交状态；只有 vCPU 驱动进退、计时和反射。驻留固件按原顺序供给/回收 VMCS02 物理页，EPT01 仍归 HVM 内存空间。
- `vmx::ept` 管真实 EPT 表，HVM 的 EPT01 使用同一套表所有者和注销约束。它不决定 EPT02 合成策略。

`pcpu` 的控制页分配、硬件切换及清理共用同一套显式生命周期操作。
输入 `vmx_guest_binding` 提供 EPT、页面归属检查和依据硬件能力生成初始字段的回调。
这些回调由可信启动装配提供，仅在调用期间使用；硬件层不识别 OS、不解释 RAM/ROM 布局，
也不保存加载器对象。页面归属清单覆盖 Guest RAM、ROM 和 EPT，用于分配别名隔离。

`mach/firmware.cpp` 提供唯一的标准 UEFI 固件启动入口（Windows 与 Linux 均通过 UEFI 引导，不再保留 OS 专用直启动入口 `boot/linux.cpp`）；
两者仅准备输入，不分配 VMXON/VMCS，也不执行 VMX 指令。初始化字段生成器仍复用
现有 C 实现。`vmem/hvmem` 的固件内存 bank 尚未整体替换为任意虚拟平台内存模型；
本次完成的是 VMCS 生命周期与启动布局的解耦。

## 构建与测试

C++ 管理源由本目录 CMakeLists.txt 声明，M2 联合配置仍由 hv/cmake/M2.cmake 配置，当前链接进 syle_hv。m2/build.py 同时复制 hv 与 hvpp。

混合语言测试入口保留在 hv/tests：instance.sh、memory_lifecycle.sh（含 SYLE_MEMORY_TEST_PROFILE=windows）、firmware_install.sh、firmware_memory_owner.sh。

[实施记录](docs/cpp20.md) 与 [目标蓝图](docs/syle_cpp20_classes.hpp) 区分已实现能力和后续迁移，蓝图不与生产头混用。

[旧固件代码的通用能力提取分析](docs/generic-extraction.md) 记录已接入实现、保留契约和不能直接迁移的策略依赖。

[VM 内存区域与 EPT](docs/ept-regions.md) 说明新接口、资源所有权、失效契约及旧运行器的迁移边界。

[vCPU 状态管理](docs/vcpu-state.md) 说明已迁入的状态、生产入口绑定和失败恢复契约。


本轮 `vclock_vdev_and_bridges` 接入范围：旧 PIO 适配器已迁入
`vm/devices/pio_adapters.cpp`，生产运行器继续通过原 C 符号调用；
`vclock` 与 `vdev` 已加入构建和宿主测试，尚未由 `vm` 持有或替代旧运行循环。
虚拟时钟输出纳秒，`vdev` 接收现有设备 tick，单位转换由装配方明确提供。
CPU/内存桥接入口分别位于 `compat/cpu_bridge.cpp` 和 `compat/memory_bridge.cpp`，
VMM 方法文件不再包含这些 C 包装函数。

本轮验证：宿主回归分段覆盖到末尾。`/tmp/syle-vclock-contracts.log` 覆盖到
profile activation 编译检查；修复编译器选择后，`/tmp/syle-vclock-contracts-tail.log`
续跑至 UART LCR；`/tmp/syle-vclock-contracts-tail-final.log` 续跑至 PIC04 UART clock；
补齐 PIT2 链接依赖后，`/tmp/syle-vclock-contracts-tail-last.log` 从该项跑到末尾并退出 0。
新增测试覆盖连续采样倒退、设备回调重入、PIT0/PIT2 端口分流和底层失败传播。
Windows/runtime 四 vCPU、host-parallel、Nested 镜像最终构建通过，生产源码与工作区一致，
内核 ELF 无未定义符号。未执行真实 Guest 启动；历史源码快照保持不变。

P0/P1 分层整理：共用 CPU 架构数据移至 `hv/abi/arch_state.h`；原生 PMU 切换所需的
纯 bank 操作也在该层，Guest CPUID/MSR 策略仍位于 `vm/vcpu/ext/pmu.*`。
逻辑 vCPU 的 C 入口分发移入 `vm/vcpu/state.cpp`，HV 不再包含 VM 头文件。
TPR 页资源移至 `hv/tpr_shadow.h`，LAPIC 交接移至 `vm/vcpu/lapic_handoff.*`。

`vm` 现在持有 `vclock`，并借用显式绑定的 `vdev`。已启动的时钟在 STOP 时暂停，
START 时恢复；采样失败阻止继续运行并进入隔离状态，资源清理可重试。
成功释放 Guest 后清除时钟绑定和设备引用。尚未新增对外 `vm.run()` 或退出事件路由。

P0/P1 验证：按实际 include 路径审计，HV→VM 反向依赖和 compat 泄漏均为 0。
新增 VM 时钟生命周期测试覆盖 STOP 暂停、START 恢复、采样失败隔离和清理重试；
完整宿主回归退出 0，日志 `/tmp/syle-p0-contracts-final.log`。
Windows/runtime 四 vCPU、host-parallel、Nested 最终镜像构建通过，相关生产源与
工作区一致，内核 ELF 无未定义符号及 C++ 全局动态构造。未执行真实 Guest 启动。


P2 迁移：HPET 模型移至 `vm/devices/hpet.*`，宿主参考时钟移至
`hv/reference_clock.*`，原生产调用点与测试直接使用新路径，无转发实现。
`vdev` 新增 HPET MMIO 提交及 IRQ3 交付，硬件提交/中断回调失败保留失败状态和收据。
`vm::step()` 提供有预算的协作轮询，外部传入 runnable 查询与单 CPU slice；
PAUSE 可暂缓一个 CPU。重入、无效 slice 结果或执行失败阻止后续 step，
成功释放 Guest 后重置调度状态。该接口目前独立验证，尚未替换旧固件运行循环。
`hv::lanes()` 是宿主执行通道回调绑定，已绑定时拒绝覆盖；目前没有连接 AP 邮箱或
替代 VMCS/EPT 生命周期管理，不能把它的 reset 当作硬件资源已释放的证明。

P2 验证：分层依赖审计为 0 违规，新增测试覆盖轮询/PAUSE、公平选择、step 回调重入、
非法执行结果、HPET MMIO 提交失败、IRQ 回调失败收据保留及 lane 绑定拒绝覆盖。
完整宿主回归 `krnl/tests/linux_host_contracts.sh` 退出 0，日志 `/tmp/syle-p2-contracts.log`。
Windows/runtime 四 vCPU、host-parallel、Nested 最终镜像构建通过，相关生产源码与工作区
一致，内核 ELF 无未定义符号；未执行真实 Guest 启动。

## 生产运行入口替换

旧 `fmg_run_entries()` 外层循环已删除。安装时通过 compat 桥接绑定稳定的执行计划，
管理 START/STEP 回调进入无参数 `vm::run()`；VM 持有 64 单元预算，处理继续、让出、
关机、复位和失败结果。并行 VMCS 进入、收据结算与设备派发仍作为一轮平台执行事务，
不能拆成任意独立 CPU 回调；原有 nested register burst 按剩余预算计费，时钟读取
收尾允许最多额外 3 单元。VM 运行失败保留锁存，空 VM 和隔离 VM 拒绝运行。

生产 `rd/wr` 已改为 host lane 读写。lane 传输按当前 owner 选择本地 VMCS 或原 AP
邮箱，保留原缓存、暂存写入及同步规则；读失败不发布输出。VMCS 绑定/解除、切换及
INVEPT 的硬件所有权仍由原 session/EPT 实现维护，lane 访问绑定不构成资源释放证明。

验证：完整宿主回归 `/tmp/syle-replace-contracts.log` 退出 0。最终无参数入口与准入
调整后，重新验证安装/注册、管理锁交接及 AGENTS 中八项核心测试；预算、提前返回、
失败/重入、未创建/已销毁 VM 拒绝执行，以及 lane 边界与失败输出均有覆盖。
默认单核、Windows 和 runtime 多核/Nested 三种最终镜像构建通过；未进行真实 Guest 启动。

### 通用物理内存生命周期

`hv/hvmem` 只接受物理 backing 和消费者回调，管理准备、发布、保留与显式关闭，不包含固件记录或 OS 宏。固件镜像准备、暖重启和旧内存记录由 `mach/mach_mem` 适配；对应 C 接口位于 `mach/mach_mem_api.h`。`compat/memory_bridge` 仅做接口转发。

## AP 指令执行边界

`vm/vcpu/instructions.*` 实现 CPUID、TSC、MSR 和嵌套指令的准入、状态转换及提交。
生产 AP 路由在嵌套 MSR、TSC、普通 MSR 之间保留明确的优先级。
输入携带本次 CPU 寄存器和退出字段；模型回调提供 CPUID profile、MSR 扩展、时钟采样及嵌套 VMCS 操作。
这些回调借用当前 CPU，不持有 VMM 或访问通用层全局状态；部分硬件提交失败后，调用方停止执行并保留资源。

`vm/devices/pio_router.*` 负责 PIO 准入和设备选择，实际设备处理器负责指令提交。
PCI 地址到设备处理器的映射由装配层提供；通用路由中没有 Guest OS 宏或特定 VM 的 PCI 布局。
`hv/runtime/firmware_runtime.cpp`（组合 `hv/runtime/*.hpp`）中的 C++20 平台适配器连接当前设备模型和 CPU profile；AP 的独立策略实现在 `hvpp/vm/ap_runtime.cpp`。
验证入口为 `hv/tests/cpu_instructions.sh`、`hv/tests/ap_instruction_dispatch.sh`。

</details>
