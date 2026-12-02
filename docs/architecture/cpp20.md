# C++20 渐进实施

本版把 C++20 接入正式内核，并迁移管理状态机、CPU 保存恢复和固件内存生命周期。
目标模型为 `vmm / vm / hv`；完整目标接口保存在
[syle_cpp20_classes.hpp](syle_cpp20_classes.hpp)。目标头只作设计蓝图，不能与生产头一起包含。

## 已进入生产调用链的对象

| 对象 | 实现 | 当前责任 |
|---|---|---|
| `vmm` | `hv/core/vmm.hpp/.cpp` | 唯一管理根，拥有 `hv` 和 `vm`；准入、启停、代次和管理者撤销 |
| `vm` | `hv/core/vm.hpp/.cpp` | Guest 创建、运行、暂停、销毁及失败后的排空状态机 |
| `hv` | `hv/core/hv.hpp/.cpp` | 物理 CPU 池资源所有权；在 VM 排空后确认内存服务关闭，再释放 CPU 资源 |
| `hvcpu` | `hv/cpu/hvcpu.hpp/.cpp` | 现有稳定执行 bank 的初始化、FX/MSR 保存、Guest 进入和宿主恢复 |
| `hvmem` | `hv/mem/hvmem.hpp`、`firmware.cpp` | 固件 RAM/EPT 原记录的打开、发布、关闭、部分失败保留和复用准入 |
| `vmem` | `hv/mem/vmem.hpp`、`firmware.cpp` | 与原 VM 身份绑定的固件布局准备、保留及热重启策略 |
| `mem_coord` | `hv/mem/mem_coord.hpp`、`firmware.cpp` | 向所属 HV 登记稳定内存服务，验证现有 CPU/Nested/DMA 关闭条件 |

公开 `hv_enable / hv_disable / hv_management_*` ABI 不变。正式调用链现在是：

1. `firmware_managed_install()` 注册原生后端。
2. `hv_management_*` 进入真正拥有状态的 C++ `vmm`。
3. `vmm` 通过 `vm` 执行原后端的 prepare/start/stop/release。
4. `fmg_prepare_runtime()` 的内存准备进入 `vmem / hvmem`；现有 `lvs_run()`
   进入 `hvcpu::run()`。
5. 关闭时先完成 VM 后端清理，再由 `hv` 验证内存服务已关闭，最后归还物理 CPU 池。

`hv/guest_control.c`、`hv/core/instance.c`、`hv/linux_vcpu_state.c` 保留为窄 C ABI
转发层。兼容的 C 控制记录通过引用视图使用同一份 C++ 状态机，没有第二套策略实现。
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
C++ 控制对象放在独立零初始化固定槽，避免被 `fmg_fresh_domain()` 的 C 清零操作覆盖。

关闭的重要条件是：

- 在向设备、DMA、VMCS 等发布任何借用之前登记 published。
- 准备失败保留失败阶段；`fwm_prepare()` 内部做过一次 unwind 不能证明全部页已释放。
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
