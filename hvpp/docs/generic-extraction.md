# 从旧固件运行器抽取通用 HV 能力

> 历史迁移记录。下文的源码路径、类型和测试结论对应当时的实现。现行代码见 [HV 类图](hv-classes.md) 与 [VM 设计](vm-design.md)。

后续更新：四级 EPT 管理与 `vmem/mem_region` 已实现，旧固件建表调用已迁入共用实现，
见 [VM 内存区域与 EPT](ept-regions.md)。vCPU 状态迁移进展见 [vCPU 状态管理](vcpu-state.md)。下文“本次提取”的叶项范围描述对应前一轮提取记录。

## 目标边界

目标主线是通过机器已有的 UEFI 启动 Windows；可选 Linux VM 由加载器直接启动。
内核 HV 不加载 OVMF，不实现虚拟 PC 平台，也不根据操作系统名字选择硬件行为。
旧固件运行器仍作为已有功能的回归调用方保留，本次未将它改成上述原生启动路径。

不能按 `firmware` 前缀删除文件。该前缀同时覆盖硬件机制、固定平台、设备模型、
严格实验策略和观测代码。迁移以实际数据依赖及失败恢复语义为依据。

## 已提取并接入的实现

| 原实现 | 通用实现 | 原调用方仍负责什么 |
|---|---|---|
| `firmware_memory.c` 的 hash/record/owned 查询 | `hv/host/page_resources.h/.cpp` 的 `owned_pages` | 提供每实例稳定清单；部分释放后按仍持有的页重建清单 |
| 同文件的 map/alloc | `page_allocator` | 提供物理页分配/映射/WB 回调、物理地址宽度、失败状态及所有权槽 |
| 同文件的 RAM/flash/MMIO 叶项编码、类型更新 | `hv/ept.hpp` 的 `ept::leaf` | 决定 GPA、权限、缓存类型和页大小；检查硬件能力、停止使用者并完成 INVEPT |
| `firmware_wbinvd.c/.h` | `vm/vcpu/ext/cache.h/.cpp` | 证明缓存操作的作用域和准入，提供真实维护及指令提交回调 |
| 先前 `arch/x86/vmx/host.c`、`linux_vcpu_backend.c` | `hvpp/hv/vmx/pcpu.cpp`、`hvpp/hv/vmx/hw/vmx_ctx.hpp` | 固定 CPU 上的执行排他性及远端清理证明 |
| 先前两套固件/Linux VMCS 分配流程 | `pcpu::open_guest_session/rebind_guest` | 启动侧提供初始字段、EPT 与页面归属查询 |

原内存调用点已经使用新 C++ 实现，不保留第二份 hash、物理页分配检查或叶项编码。
缓存事务的旧 C 源和头已移除，所有调用点引用新的模块头；C 符号继续作为语言边界。
不存在新的 compat 目录。新实现无需固件布局头、OVMF 镜像、Linux 内存类型或 OS 宏。

### 所有权和失败规则

- 归属清单是调用方提供的开放寻址表，空值为零，不单独删除探测链中的键。
- 原始分配值必须满足对齐、物理地址上限及唯一性；违反时在 WB/map/zero 之前隔离。
- 合法分配先登记页令牌，再执行 WB/map/zero。后续失败保留令牌，供原关闭流程重试。
- 非空所有权槽不得再次分配覆盖；隔离状态不得继续分配。
- 页资源组件不在析构时隐式释放，也不自行推断 VMCS、Nested 或设备 DMA 已停止。
- EPT 接口当前只编码基础的可读 4 KiB/2 MiB 叶项；不宣称实现任意 GPA 页表构造、
  execute-only、在线映射事务、跨 CPU invalidation 或 nested EPT 合成。
- 缓存事务保留不可逆操作后的失败锁存、重入拒绝和 RF/中断影子/RIP 提交顺序。
  它不默认执行宿主 WBINVD，也不把硬件支持当作安全执行权限。

## 不能直接搬入通用 HV 的部分

| 文件或文件族 | 实际内容和处理结论 |
|---|---|
| `firmware_layout.*`、`firmware_memory.c` 剩余部分 | 固定 RAM/ROM 地址、flash 复制、PCI MMIO 窗口、镜像重置；归平台/启动，不能当作通用 EPT 布局 |
| `firmware_vcpu_plan.*`、`hvpp/mach/*` | 复位或 direct64 启动状态；归加载器，不是 VMX 能力 |
| `core/firmware_rom.h`、`firmware_code_rom.*`、`firmware_vars_*` | 镜像、flash 命令、变量存储和一次性写入策略；目标主线不需要 Guest 固件，但仍须先解除旧运行器引用 |
| `firmware_fwcfg*`、`firmware_ramfb*`、`firmware_display*` | fw_cfg、RAM framebuffer 与显示设备；设备模型，不迁入 HV |
| `firmware_cmos*`、`firmware_piix_pm*`、`firmware_pmtimer*`、`firmware_port92*`、`firmware_cpuhp_absent*`、`firmware_tpm*` | PC 平台设备或缺席设备响应；不属于 CPU/EPT 内核 |
| `firmware_cpu_mode.*` | 带 RAM 上限、CR3 固定内存判断、OS 编译宏，且禁止离开 long mode 的受限模型；需重新定义 CPU 能力和模式转换契约后才能泛化 |
| `firmware_cpu_profile.*`、`firmware_active_cpu*`、`firmware_boot_cpu*` | 固定 CPUID 暴露及实验模式；保留硬件采样与虚拟 CPU 策略的边界，不能机械移植 |
| `firmware_halt.*`、`firmware_pause.*`、`firmware_tsc_read.*`、`firmware_preemption_resume.*` | 含指令取址、固定控制位、特定标志/特权级约束或时钟身份检查；需要把通用退出处理与策略拆开 |
| `firmware_apic*`、`firmware_irq*`、`firmware_clock_apic*`、`firmware_timer*` | LAPIC/平台定时器模型、固件交接及注入收据混合；事件提交机制可进 HV，设备/频率/交接策略不进 |
| `firmware_accessed_cas.*`、`firmware_dirty_cas.*` | Guest 页表 A/D 位的原子操作，使用的是 x86 PTE 位 5/6，不能误当作 EPT A/D 位 8/9；当前仍与事务结果类型相连 |
| `firmware_mmio_memory.*`、`firmware_observer_stack.*` | 页表遍历/指令读取混入固件内存访问及观测；应先抽出地址空间读取接口 |
| `core/firmware_vcpu.h` | 保存执行 bank、设备模型、启动状态和收据；按字段拆分，不能整体重命名为通用 vCPU |
| `core/firmware_host_pool.h`、`firmware_host_parallel.inc` | CPU 会话/邮箱与固件 VM 全局对象、平台策略混合；CPU 执行服务需进一步独立 |
| `firmware_managed.inc`、`runtime/firmware.c` | 现有装配和清理证明汇总点；必须保持资源回收顺序，不是可直接搬运的 HV 类 |
| `firmware_*observe*`、`firmware_*trace*`、`firmware_boot_perf.inc`、`experiments/*` | 诊断或实验入口；不进入通用生产接口 |

## 后续依赖顺序

1. 当前受支持的 vCPU 状态机制已迁入 C++；继续拆分退出处理策略与地址空间读取。
2. 将物理 CPU 会话和远端邮箱执行从固件 VM 全局状态中分离。
3. 默认 VM 已接入通用 `vmem/EPT`。继续拆出布局适配器借用的固件页清单和镜像 API，才能移除剩余 code/vars/warm-reset 接口。
4. 实现沿用宿主 EFI 环境的 Windows 启动装配，再退出旧 OVMF 主路径。

本次提取不能作为原生 Windows 启动、多 VM 调度、设备直通或 IOMMU 隔离已经完成的证据。

## 本次验证

- 完整宿主合同测试退出 0：`/tmp/syle-generic-extract-full.log`。
- default/windows/runtime/debug 四种 M2 image 构建退出 0：
  `/tmp/syle-generic-extract-{default,windows,runtime,debug}.log`。
- 普通及 Windows 内存生命周期通过，包括部分释放、隔离和 retained reset。
- 新增独立页资源/EPT 测试覆盖散列碰撞/满表、不同实例、WB/map 失败后保留令牌、
  重复与非法分配在内存操作前隔离、非空槽拒绝、叶项权限/类型/范围验证。
- 原 WBINVD、严格 retirement 和 nested cache 提交测试通过。
- `git diff --check` 通过。未运行真实 Guest/VM-entry，未提交。

## 收敛基线对齐说明

- 当前纯 C++20 四层收敛基线保持 `hv` / `hvmem` / `hvcpu` / `hvdev` 四类核心抽象；Nested L2 VMCS 同步通过 `sync_nested_l2_vmcs_ctx` 接收 `hv_nested_l2_ctx` 状态快照，另有 `enter_nested_l2`、`drain_nested_l2`、`get_nested_l2_state`、`clear_nested_l2_vmcs` 等类型化交接入口。
- `mach/umach.cpp` 注入 `host_ops.iommu` / `host_ops.pci_cfg` 并经 `hvdev` 绑定 `vmm::devmgr` 后端；`hv/svm/svm_nested_engine.{hpp,cpp}` 保持纯 C++20 软件引擎编入核心库，`svm::backend` 硬件入口保持显式 `unsupported`（不声称已验证真实 VT-d/PCI-DMA 或 AMD SVM 硬件）。
