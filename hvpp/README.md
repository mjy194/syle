# HV C++ 对象框架

目录按对象职责划分。管理类只操作自身持有的状态；旧 C 管理入口和管理根装配集中在 `compat/legacy_bridge.*`。其他 C/汇编入口仍保留所属模块的 ABI。

```
hvpp/
├── vmm.hpp / vmm.cpp        管理根：拥有 HV、VM，协调启停和回收
├── vmm_memory.cpp          VMM 内存装配
├── vmm_cpu.cpp             VMM CPU 绑定与解除
├── memory_binding.hpp      VMM 持有的稳定组件组合
├── vm/
│   ├── vm.hpp / vm.cpp     Guest 生命周期及已绑定组件
│   ├── vmem/               Guest 内存区域、映射及 EPT 协调
│   ├── vcpu/               CPU 状态、执行生命周期与入口事件
│   ├── vclock.*            独立虚拟时钟对象
│   └── devices/            vdev、PIO 提交事务与现有设备适配器
├── compat/                 管理、CPU、内存 C 入口与管理根装配
├── hv/
│   ├── hv.hpp / hv.cpp     宿主虚拟化资源生命周期
│   ├── hvcpu.hpp / .cpp    执行 bank 的保存、进入、宿主恢复
│   ├── cpu_native.* / cpu_entry.S 原生状态切换与汇编入口
│   ├── cpu_controls.hpp   CR/EFER 与 VMCS 控制提交
│   ├── page_resources.*   物理页归属、分配和失败保留
│   ├── ept.hpp / .cpp     四级 EPT、大小页映射、失效与关闭协调
│   ├── ept_tables.h        现有 C 调用方的页表操作边界
│   ├── vmx_session.hpp/.cpp VMXON、VMCS 生命周期与失败保留
│   ├── vmx_native.hpp/.cpp 物理 CPU 绑定、原生 VMX 操作
│   ├── hvmem.hpp / .cpp    内存资源持有、发布、失败保留和释放
│   ├── mem_coord.hpp      内存使用者的关闭协调
│   ├── cpu_abi.h           CPU C/汇编边界
│   └── memory_api.h        内存 C 接口
├── boot/                   启动装配，不属于硬件虚拟化层
│   ├── linux.cpp           现有 direct64 加载器的初始状态及内存清单适配
│   └── firmware.cpp        固件复位状态及虚拟平台内存清单适配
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

`vcpu → hvcpu` 已接入现有 BSP/AP bank 的运行入口；VMCS 分配、解绑、释放与物理 CPU 绑定实现已迁入本目录的 C++ 后端；资源记录仍保持既有 C ABI 布局，运行器继续负责装配和跨核清理证明。`vdev/vclock` 尚未迁移，不创建占位类。正式后端仍为单 VM；两个管理根的对象隔离测试不代表支持并行运行多个 Guest。

## 启动与硬件边界

`vmx_session::open/rebind` 共用同一套控制页分配、硬件切换及清理流程。
输入 `vmx_guest_binding` 提供 EPT、页面归属检查和依据硬件能力生成初始字段的回调。
这些回调由可信启动装配提供，仅在调用期间使用；硬件层不识别 OS、不解释 RAM/ROM 布局，
也不保存加载器对象。页面归属清单覆盖 Guest RAM、ROM 和 EPT，用于分配别名隔离。

`boot/linux.cpp` 保留现有直启动入口，`boot/firmware.cpp` 提供固件启动入口；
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

P0/P1 分层整理：共用 CPU 架构数据移至 `hv/arch_state.h`；原生 PMU 切换所需的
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
