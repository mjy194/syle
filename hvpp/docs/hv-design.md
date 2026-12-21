# Syle HV 层（`hvpp/hv/`）详细设计与收口终态规范

> 基线：`mjy194/syle` 分支 `hv_refactor`（`602f1a32ede8f9a4bd395cff74a6e7bbcabd82dd`，M10 后），面向 freestanding C++20 bare-metal x86-64 Type-1 Hypervisor。
> 验收口径：本文档区分“设计终态”、“代码已编入”、“生产调用链已切换”与“真实硬件已验证”；不以文件数量作为收口判据，而以能力矩阵与边界/调用者清单清零或明确保留为准。
> **后续演进注记（`8656aa87`）**：下文 §2.1–§2.2 中提及的 `hv/abi/*`、`hv/host/*` 过渡例外及 `hvpp/mach/` 旧过渡文件已全部退役（其中 `hv/tests/arch_closure.sh` 直接禁止 `hv/abi/*`、`hv/host/*`、`hvpp/hv/hvcpu.cpp` 及 `hvpp/mach/umach_*`），VM 层现行基线与收口规范以 `hvpp/docs/vm-design.md` 为准。

---

## 1. 定位、核心抽象与硬性约束

- **层次定位**：位于 4 层有向无环图（`krnl -> vmm -> vm / hv`）最底层，仅提供硬件虚拟化机制与资源生命周期，不感知 Guest OS、调度策略与机器装配。
- **核心抽象（4 个核心类 + 1 个值类型头，不新增第 5 个 manager）**：
  1. `syle::hv`（`hv.{hpp,cpp}`）：后端生命周期总控、物理 CPU 启停、`make_cpu` 单一工厂点、Stage-2 根计数。
  2. `syle::hvmem`（`hvmem.{hpp,cpp}`）：Per-VM Stage-2 地址空间（EPT / NPT）所有权与物理页生命周期。
  3. `syle::hvcpu` / `syle::hvcpu_slot`（`hvcpu.{hpp,cpp}`）：统一 vCPU 执行接口与无堆原位槽位（2048 字节对齐存储，析构泄露即 `__builtin_trap()`）。
  4. `syle::hvdev`（`hvdev.{hpp,cpp}`）：直通物理 PCI 设备原语与固定容量 IOMMU DMA 映射表。
  5. `hv_types.hpp`：跨层值类型（`hv_status`、`hv_vendor`、`host_ops`、`hv_caps`、`mem_perm`、`hv_gprs`、`hv_sregs`、`hv_cpu_controls`、`event_type`、`hv_event`、`exit_reason`、`hv_exit`、`pci_bdf`、`pci_bar_info`）。
- **编译与内存约束**：`-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror`；零 `.init_array`/`.fini_array`/堆分配/全局动态构造；公开 API 零裸指针所有权；零 Guest OS 宏。

---

## 2. 对外边界总表与可检验规则

### 有界运行迁移：VM、HVM 与 HVCPU

- 现有固件 START/STEP 一次只安排一颗 vCPU 的一个前台回合，并返回管理层。
  VM 刷新 Guest 时钟并交给 HVM 从确切成员里轮转出下一颗；krnl 仍只负责
  把该回合派到指定物理核、等待 resident AP 确认，且超时不假定请求已经取消。
  成员忙或已停止时，不消费计时器/中断，也不发布 I/O；有确认的未入场
  回合在旧管理 ABI 下有界返回，未确认的 AP 不等于未执行。
- `vm::run` 接回来源 vCPU 和统一动作，沿用同一套设备总线与事务完成。
  `hvm::run` 验证 CPU 与这台 HVM 的槽位绑定，再通过 HVCPU 在该 core
  执行。原 STEP 走同一个前台入口；PIO 仍然是 stage、同 CPU 兑现、publish。
  仅支持原来的单前台运行，不承诺多个物理核并行跑本 VM。
- 支持的 directed fixed/INIT/SIPI 仍从既有 x2APIC ICR exit 发出。HVM 只对
  本机已加入的槽路由，fixed 交给目标软件 LAPIC；INIT 改变目标的等待状态；
  SIPI 的 CS:RIP 只在目标的 pCPU 回合安装。没有新增广播/逻辑寻址模式。
- 停止分两步：HVM 关闭下一个回合的入场，已准入的回合和 I/O 照常结清；
  直到该回合（含总线操作/CPU 兑现）退役才确认。固件仍先收齐 AP 请求再
  释放共享资源。本阶段未新增物理 kick 或 VMX 时间抢占；入场次数有界不等于
  承诺任意 Guest 的硬件执行时长。
- 原 Legacy MMIO、内存断点观察和物理 Nested 清理顺序保持不变。
  L2 反射的 VMCS12 写回、选中 VMCS 身份校验及 L1 硬件状态恢复已在 VMX
  后端执行，使用现有 HVCPU transition guard，不从回调重新取同一把锁。
  每核暂存快照只认对应 vCPU 和 VMCS02，不能以旧回合代替本次退出。原本就
  在 VMX 处理的本地 EPT02 补页逻辑不改。
- VM 层还协调 L1 VMX 指令、虚拟 entry 状态和嵌套计时器，尚不是完全
  后端闭环。软件门禁、Nested 镜像编译和 TCG 启动均不等于真实 Nested。


### 2.1 调用方边界矩阵（正式允许列表 vs 过渡入口 vs 禁止依赖）

| 调用方 | 正式入口允许列表（Allow-List） | 过渡入口（需逐项证明退役） | 禁止的生产依赖（严禁新增，现存必须整改） |
| :--- | :--- | :--- | :--- |
| **`vmm` / `vmm::memmgr` / `vmm::devmgr`** | `hv::init_backend<Backend>`, `shutdown_backend`, `enable_on_cpu`, `disable_on_cpu`, `make_cpu`, `make_cpu_as`, `destroy_cpu`, `hvmem::init/destroy/map/unmap/protect/flush`, `hvdev::probe/quiesce_and_reset/bind_iommu/unbind_iommu/read_bar/configure_msix`, `hv_types.hpp` | `hv/abi/cpu_abi.h`（`hvpp/vmm_cpu.cpp`）；`hvmem` 旧 `physical_backing_ops` 生命周期已于 Phase D1 迁出至 `mach/backing_lifecycle.hpp`；`hv::bind_backend`、`make_ept_mmu`（Phase C1）与 `hv::bind_lanes`/`bind_lane_access`/`reset_lanes`/`host_lane.h`（Phase C2）已退役 | 直接 `#include` `hv/vmx/*`（除 `vmx::backend` 模板实参注入）、`hv/svm/*`、`hv/host/*` 内部实现 |
| **`vm` / `vm::vcpu` / `vm::vmem`** | `hvcpu` 统一虚接口（`bind_pcpu`, `unbind_pcpu`, `pin_pcpu`, `get/set_regs`, `get/set_sregs`, `get/set_msr`, `set_controls`, `inject_event`, `request_irq_window`, `run(hv_exit&)`, `vcpu_id`, `bound_pcpu`, `backend_vendor`, `quarantined`）、`hvmem` 只读/Stage-2 接口、`hv_types.hpp` | `hv/abi/*`；`hvcpu` 旧 C-bank（`attach_legacy_bank`, `bind_native`, `bind_architecture`, `read/write_register`, `write_controls`, `read/write_extended`, `backend_read/write_*`, `run(lvs_ops*)`, `restore_host`）已于 Phase D2 迁出至 `vm/vcpu/legacy_bank.hpp` 与 `vm/vcpu/state.cpp`；`run_list` 与 `hvcpu` Nested hooks（Phase C1）及 `hv::read_lane`/`write_lane`/`enter_lane`（Phase C2）已退役 | 直接 `#include` `hv/{vmx,svm,host}/*` 与 `hv/vmx/nested/*` 已清零（`hv_access.h`/`runtime_parallel.cpp`/`vm/vcpu/state.h` 切至 `hv/abi/cpu_abi.h`，`ap_runtime.cpp`/`runtime_parallel.cpp`/`nested/orchestrator.{h,cpp}` 切至 `hv/abi/nested_ops.h`，`vmem/vmem.{hpp,cpp}` 切至 `hv/abi/mmu.hpp`，`vmem/firmware_ram_access.cpp` 切至 `hv/abi/page_allocator.h`，由 `arch_closure.sh` 静态门禁分别在默认与 `-DSYLE_HOST_PARALLEL` 双配置下强制校验全部 `vm/*`、`vmm/*` 零 `hv/host/*` 与零 `firmware_host_pool.h` 传递依赖、全部 `mach/*` 零 `firmware_host_pool.h` 传递依赖、`hv/hv.hpp` 与 `hv/abi/cpu_abi.h` 四配置零 `hv/host/*` 与零 `firmware_host_pool.h` 传递依赖，且 `vm/vmem/*` 零 `hv/hv.hpp` 传递依赖）；Phase C3 已通过将 `enum fmp_operation` 收口至纯 C11 ABI 头 `hv/abi/cpu_abi.h` 彻底切断 `runtime_parallel.cpp -> hv/abi/cpu_abi.h -> hv/core/firmware_host_pool.h` 传递依赖 |
| **`mach`（机器装配）** | 通过 `host_ops` 向下注入平台回调（`page_allocator_ops`, `clock_ops`, `smp_ops`, `iommu_ops`, `pci_cfg_ops`），通过 `vmm` / `umach` 装配 | `hv/abi/cpu_abi.h`、`mach/backing_lifecycle.hpp`（Phase D1 从 `hvmem` 迁出）、`mach/umach.cpp`（唯一 `vmx_backend.hpp` 注入点：向 `vmm::init_hv_backend<vmx::backend>(host_ops)` 注入真实 `pages`/`smp` 回调并保留 `vmx_backend_ops()` 供 exit dispatcher） | 直接 `hv/host/*` 与其余 `hv/vmx/*` 引用已清零（`firmware.cpp`/`firmware_machine.cpp`/`umach.cpp` 切至 `hv/abi/cpu_abi.h` 与 `hv/abi/page_allocator.h`，`umach_runtime.cpp` 切至 `hv/abi/nested_ops.h`，`mach_mem.cpp`/`pci_passthrough.cpp`/`firmware_mem_binding.hpp` 已全部清零 `hv/vmx/*`，宿主 SMP/内存/外设/VT-d/Nested 胶水已迁回 `krnl/hv_host_*.cpp`、纯 Guest 访问与 PCI 直通虚拟化迁回 `vm/vmem/guest_access.{hpp,cpp}` 与 `vm/devices/pt_device.{hpp,cpp}`，`hvpp/mach/` 仅保留 `mach.{hpp,cpp}` 与 `umach.{hpp,cpp}`；内核态机器装配已迁入 `krnl/hv_host_mach.cpp`（与 `SYLE_NESTED_VMX` 下的 `krnl/hv_host_nested.cpp` 作为唯二 `hv/vmx/vmx_backend.hpp` 注入点），由 `arch_closure.sh` 强制校验 `mach/{mach,umach}.cpp`、`vm/vmem/guest_access.cpp`、`vm/devices/pt_device.cpp`、`vm/nested/orchestrator.cpp` 零 `krnl/` 与零 `hv/vmx/*` / `hv/svm/*` 传递依赖，`krnl/hv_host_{smp,mem,devs,pci_vtd}.cpp` 零 `hv/vmx/*` / `hv/svm/*` 传递依赖） |
| **`krnl` / C / 汇编边界** | `hv/abi/` 中确有需要的 C/汇编布局与边界头（`arch_state.h`, `cpu_abi.h`, `cpu_exit.h`, `event_fields.h`, `exit_kind.h`, `hw_field.h`, `instance.h`, `msr_list.h`, `nested_ops.h`, `page_allocator.h`, `retire.h`） | `krnl/tests/nested_*.c` 对 `hv/vmx/nested/*` 的直接测试引用、`krnl/host-tests/linux_vcpu_native.c` 与 `krnl/tests/guest_pmu.c` 对 `cpu_native.h`（`krnl/main.cpp` 已切至 `hv::probe_platform()`） | 不得以固定符号计数冻结内部重构；测试脚本参数可随内部 TU 合流同步更新 |

### 2.2 边界检查规则（可自动检验）
- **直接与传递 `#include` 检查**：对 `hvpp/vm/`、`hvpp/vmm*`、`hvpp/mach/`、`krnl/` 执行 `#include` 路径扫描（含传递头包含），禁止出现上述“禁止的生产依赖”列中的路径。
- **反规避规则**：声明为禁止的生产依赖，**严禁**通过改文件名、换目录或新增转发头（forwarding header）隐藏依赖；必须改调用点或收窄为正式接口/ABI 边界头。
- **豁免边界**：`hvpp/docs/` 等历史设计文档，以及确有 C/汇编跨语言调用需求的 `hv/abi/*` 边界头，不计入越界违规。

---

## 3. “只剩一套实现”能力矩阵（三分口径）

> **“单一实现”定义**：凡能力表声明支持的能力，新入口（`hv` / `hvmem` / `hvcpu` / `hvdev`）与旧入口必须共享同一份**有状态的底层生产实现**。允许各自保留极薄的适配层，**严禁**新旧入口各自维护一套独立的 EPT 根、VMCS/VMCB 状态或生命周期。未接通能力必须显式返回 `hv_status::unsupported`。

| 能力域 | 目标唯一底层实现 | 实现已编入 | 生产调用链已切换 | 真实硬件已验证 | 验收要求 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **厂商探测 (`probe`)** | `vmx::backend::probe` / `svm::backend::probe` | **是**（`detect_host_vendor()` / `detect_phys_addr_bits()` / `vmx::probe_caps()` 与 `hv::probe<Backend>` / `hv::probe_platform()` 已统一） | **是（VMX）**（`krnl/main.cpp -> syle::hv::probe_platform() -> vmx::probe()` 与 `hv::probe<vmx::backend>` 共用同一套 CPUID 厂商与物理地址位宽探测实现） | **否** | 统一 `probe` 生产调用，模拟与实机分项报告 |
| **Stage-2 MMU (`mmu_init/destroy/map/unmap/protect/flush`)** | `vmx::backend::mmu_*` 共享 `vmx::ept` 有状态实现；`svm::backend::mmu_*` 共享 NPT | **是（VMX）**（`vmx::backend::mmu_*` 与 `mmu_managed_*` 共用 `g_ept_spaces[]` / `vmx::ept`，由 `hvmem` 统一持有并跟踪 `hv._active_mems`、vCPU 与唯一借用视图以强制先排空再释放；SVM 仍 `unsupported`） | **是（VMX）**（生产 `umach::install()` 已向 `vmm::init_hv_backend<vmx::backend>(host_ops)` 注入真实 `pages`/`smp` 回调；`firmware_mem_binding` 已收口为 `hvmem` 并绑定 `root.arch()`，`vmm::shutdown()` 按 `on_unbind -> unbind_memory -> on_destroy(revoke+release_managed) -> shutdown_backend -> reset` 顺序回收） | **否** | **首批纵向交付**：`hvmem` 与生产 `firmware_mem_binding` 共用 `vmx::backend` 内同一份 `vmx::ept`，单所有权先排空再释放，失败保留状态可重试 |
| **物理核启停 (`enable_pcpu` / `disable_pcpu`)** | `vmx::backend` 共享 `vmx_session` / `cpu_native`；`svm::backend` 共享 SVM 启停 | **是（VMX）**（`vmx::backend` 经 `register_pcpu` 借用唯一 `lvh_context` 并调用 `vmx_session::open_cpu/close`；未注册核仍返回 `unsupported`；SVM 仍 `unsupported`） | **是（VMX）**（生产 `hv/host/host_mp.cpp` 的 BSP `pcpu_id=0` 与 AP `pcpu_id=1..HOST_AP_LIMIT` 启停已切至 `vmx::backend::register_pcpu`/`enable_pcpu`/`disable_pcpu`/`unregister_pcpu`） | **否** | 与旧入口共用同一套 VMXON/VMCS 硬件启停实现 |
| **vCPU 软件状态 (`cpu_init/destroy`, `get/set_regs/sregs/msr/xstate`, `set_msr_swap_list`, `set_controls`, `inject_event`, `request_irq_window`)** | `hvcpu_impl<Backend>` -> `Backend::cpu_*` 共享 VMCS/VMCB 状态 | **是（VMX 完备）**（已实现 `hv_xstate` 布局 v1/FXSAVE 固定容量/能力掩码/非运行并发保护/异构 pCPU 迁移兼容校验、8 个基本 MSR 含 `KERNEL_GS_BASE`/`TSC_AUX`、后端自有 4 KiB 硬件页 `set_msr_swap_list` 与 VMCS `0x200a`/`0x4014`/`0x2006`/`0x400e` 同步） | **是（VMX typed 路径已接通，`hvcpu` 旧 C-bank 已于 Phase D2 迁出退役）**（`read_extended`/`write_extended` 与 `hv_xstate`+6 MSR 已完成等价性证明） | **否** | 与 VMCS 硬件状态合流，不保留独立影子副本 |
| **vCPU 硬件绑定与执行 (`cpu_bind`, `cpu_unbind`, `cpu_run`, Nested 边界)** | `hvcpu_impl<Backend>` -> `Backend::cpu_*` 共享 `vmx::pcpu` / `vmx_entry.S` 与 `vmx::vcpu::nested_ctx` | **是（VMX 完备）**（`cpu_bind/unbind` 经 `smp_ops::call_on_pcpu` 单所有权切换与未确认超时隔离重试、`INVEPT` 与 `unbind` 解耦、`vmx::vcpu::nested_ctx` 持有每 vCPU VMCS12/VMCS02/EPT02 状态并强制先排空 L2 再迁移或销毁，`cpu_run` 运行态并发保护与 `raw_reason` 解码） | **是（BSP/AP/Nested 生产路径统一经 `hvcpu::run` 进入 `vmx::vcpu`）**（Nested 生产装配由 `krnl/hv_host_nested.cpp` 经 `vmx::backend::attach_nested` 绑定至 `vmx::vcpu::nested_ctx`；旧 `hvcpu` C-bank 与 `vmx_nested_glue.cpp`/`vmx_nested_types.h` 均已退役） | **否** | 接通同一份 VMCS 绑定与 VM-entry/exit 实现；已退役旧 C-bank 与旧 Nested 胶水由 `arch_closure.sh` 门禁禁止复活 |
| **PCI 直通与 IOMMU (`hvdev`)** | `hvdev`（包含物理 PCI 实现并使用 `host_ops.iommu`） | **是**（已编入核心构建，`host_dma_flush_iotlb` 接通真实 DRHD `vtd_inv_context_and_iotlb`；`pci_pt.sh` 与 `host_dma_lifecycle.sh` 全量通过） | **是（VT-d）**（`mach/umach.cpp` 已向 `vmm::init_hv_backend<vmx::backend>(host_ops)` 注入 `iommu_ops`/`pci_cfg_ops` 并经 `hvdev` 绑定 `vmm::devmgr` 生产后端、在停机路径执行 `quiesce_and_reset` / BDF 级 `host_dma_flush_iotlb` / `host_dma_disable`，`mach/vm/vmm` 不依赖 PCI 私有实现） | **否** | 切换生产调用链经 `hvdev`，`mach` 不直接依赖 PCI 私有实现 |
| **AMD SVM (`svm::backend`)** | `svm::backend`（NPT + VMCB） | 仅骨架与 concept 对齐 | **否** | **否** | 未接通真实硬件前保持显式 `unsupported`，留总验收清单 |

---

## 4. Nested 虚拟化与宿主服务归属切分

### 4.1 Nested 虚拟化（按机制 vs 策略，不按文件名整片挪）
- **留在 `hv` 厂商后端**：L1/L2 VMCS 影子状态（`vmx_nested_vmcs_state`）、Shadow EPT / Sparse EPT / AD 位跟踪（`nested_ept*`, `vmx_nested_shadow_ept`）、本地 `invept` 刷新、SVM VMCB 嵌套引擎（`svm_nested_engine`）及单次硬件指令/操作数读写原语。
- **归属 `vm` / `mach`**：何时推进 L2、exit 注入 L1 还是 L0 拦截、L1/L2 调度与 AP 协同编排（`vm/nested/orchestrator.{hpp,cpp}` 持有策略编排且零 `hv/vmx/*` 与 `krnl/` 依赖；`krnl/hv_host_nested.cpp` 仅负责宿主页/TSC/GVA 原语与 `vmx::backend` 回调注入）。

### 4.2 宿主服务归属（`host_ops` 注入 vs `hv` 内部保留）
- **由 `mach` / `krnl` 通过 `host_ops` 向下注入**：
  - `page_allocator_ops`（物理页分配/释放，替代上层直调 `host/page_resources.*`）。
  - `clock_ops`（参考时钟/TSC 标定，替代 `host_clock_hv` / `reference_clock` 对上层泄漏）。
  - `smp_ops`（仅提供 pCPU 标识、异步通知 `kick_pcpu` 与跨核同步调用确认 `call_on_pcpu`，替代上层直调 `host_mp` / `host_parallel`；EPT 失效的时机、范围与完成条件由 `hvmem`/Stage-2 决定并由后端执行，目标集合须覆盖所有可能保留该 root 旧转换的 pCPU 或由等价代际机制保证安全）。
  - `iommu_ops`（DMA 映射/解绑/IOTLB 刷新）与 `pci_cfg_ops`（PCI 配置空间读写）。
- **留在 `hv` 内部**：VMX/SVM 共用的 CPU 探测位于 `backend/hv_backend.hpp`，物理 PCI 实现位于 `hvdev.cpp`。
- **过渡遗留（待退役，不通过换目录算收口）**：`host/host_lane.h` 与 `hv::bind_lanes` 已于 Phase C2 物理删除；`host/host_mp.cpp` 在 `read_lane`/`write_lane`/`syle_hv_{read,write}_lane` 边界直接强制物理通道就绪检查（未初始化/已关闭/越界均返回 `false`），同时允许 `vmm` `DRAINING` 停机阶段在物理核关闭前执行获准的 VMCS 快照读取（普通 Guest 执行与写准入由上层 `vmm`/`umach` 状态机拦截）；`host/host_pool.*` 保留为 `hv/runtime/` 的旧执行通道宿主存储，且已由 Phase C3 双配置门禁隔离在 `hv/host/` 内不再向 `vm/`、`vmm/`、`mach/`、`hv/hv.hpp` 或 `hv/abi/cpu_abi.h` 泄漏。

---

## 5. 资源关停顺序、身份校验与隔离态总表

### 5.1 两层关停顺序（区分调用者职责与接口强制条件）

1. **每 VM / 资源组关闭**（单 VM 清理只关闭自己持有的 `hvdev` / `hvcpu` / `hvmem` 根；不得因关停单台 VM 而停掉仍被其他 VM 使用的 pCPU 或 `hv` 后端）：
   - *调用者顺序*：先停止接纳新工作、阻断设备继续 DMA 与 vCPU 继续执行，再按依赖清理：
     1) `hvdev::quiesce_and_reset()` -> `hvdev::unbind_iommu()`（至该设备 `_dma_count == 0`）；
     2) `hvcpu::unbind_pcpu()` -> `hv::destroy_cpu(slot, mem)` / `slot.destroy(mem)`（至该 VM 的 `mem._active_vcpus == 0`）；
     3) `hvmem::destroy(host)`（只释放该 VM 自己持有的 Stage-2 根，将 `host._active_mems` 减 1；其他 VM 的 `hvmem` 不得阻塞本 VM 销毁）。
   - *接口强制条件*：`hvmem::destroy(host)` 在 `mem._active_vcpus != 0` 时返回 `busy`；`hvcpu_slot::destroy(mem)` 在 `_mem_id != &mem` 时返回 `invalid_arg`；`hvdev::~hvdev()` 在 `_dma_count != 0`、`hvcpu_slot::~hvcpu_slot()` 在 `_occupied`、`hvmem::~hvmem()` 在未关闭时均触发 `__builtin_trap()`。
   - *失败语义*：任一步失败必须保留其自身所有权及所依赖的下层资源（禁止释放下层计数或清除 owner）。

2. **每后端 / 物理 CPU 关闭**（调用者须分别满足：全部直通 DMA 已解绑、全部 vCPU 已销毁、全部 Stage-2 根已释放即 `host._active_mems == 0`，且所有物理核已退出根模式）：
   - *调用者顺序*：`hv::disable_on_cpu(pcpu_id)`（各核退出 VMX/SVM 根模式）-> `hv::shutdown_backend()`。
   - *接口强制条件*：`host._active_mems` 仅跟踪 Stage-2 根计数，DMA 与物理核退出为独立前置条件；当前 `hv::shutdown_backend()` 仅清除后端分派与 `_host_ops` 并把 `_ready` 置 `false`，**不在代码内强制校验 `_active_mems == 0` 或物理核已关闭**，该顺序由调用者保证（而析构安全由 `hvdev`/`hvcpu_slot`/`hvmem` 各自 fail-stop 兜底）。
   - *旧代次与延后清理规则*：`hvmem::bound_to(host)`（vCPU 准入）要求 `host.is_ready()` **且** `_owner_id == &host` **且** `_owner_epoch == host.backend_epoch()`；重启 `hv` 后旧代次 `hvmem` 不可用于任何新 vCPU 准入。`hvmem::destroy(host)`（清理身份）仅校验 `_owner_id == &host` 与 `_active_vcpus == 0`，使用自身按值保存的 `stage2_ops _stage2` 执行销毁（即使同一存活 `hv` 已重启进入新 epoch，无论 `host.is_ready()` 为真或假，仍可清理上一代地址空间；但允许延后清理不等于调用者可提前销毁清理所需的底层物理页或硬件上下文）。

### 5.2 部分失败隔离（Quarantine）与允许操作矩阵

> **预检拒绝 vs 隔离**：纯 `busy`（如 `_active_vcpus != 0`）或错 owner（`invalid_arg`）的预检拒绝**不改变对象状态**，不触发隔离；仅底层硬件/后端 teardown 实际失败才进入隔离态。

| 对象 | 触发隔离条件 | 隔离后拒绝操作（`invalid_state`） | 隔离后允许操作 | 析构泄露 |
| :--- | :--- | :--- | :--- | :--- |
| **`hvmem`** | `destroy(host)` 调用 `_stage2.destroy(_root_pa)` 失败 | `valid()`=`false`、`bound_to()`=`false`；`init`, `map`, `unmap`, `protect`, `flush`, `acquire_vcpu` 全部拒绝 | 仅允许 `destroy(host)` 幂等重试；成功后解除隔离并释放 `_active_mems` | 未关闭或仍发布即 `__builtin_trap()` |
| **`hvcpu` / `hvcpu_slot`** | `bind_pcpu` 换核解绑失败、`bind_pcpu` 底层硬件失败（`hw_fault`）、`unbind_pcpu` 或 `destroy` 调用 `cpu_unbind` / `cpu_destroy` 失败 | `quarantined()`=`true`；`bind_pcpu`, `unbind_pcpu`, `get/set_regs`, `get/set_sregs`, `get/set_msr`, `set_controls`, `inject_event`, `request_irq_window`, `run` 全部拒绝 | 仅允许 `hv::destroy_cpu(slot, mem)` / `slot.destroy(mem)` 重试解绑与销毁；成功后清空 `_occupied` 并释放 `_active_vcpus` | `_occupied` 为真即 `__builtin_trap()` |
| **`hvdev`** | `bind_iommu` flush 失败且回滚 `unmap_dma` 失败**或回滚 `unmap_dma` 成功但后续回滚 `flush_iotlb` 失败**；或 `unbind_iommu` 解绑/flush 部分失败 | `iommu_quarantined()`=`true`；**拒绝所有新的 `bind_iommu()`** 与**所有有效的 `configure_msix()`**（不止重叠区域） | 允许受控 **`quiesce_and_reset()`**、**`unbind_iommu()`** 清理重试，以及只读查询（`read_bar`, `probed`, `bdf` 等） | `_dma_count != 0` 即 `__builtin_trap()` |

---

## 6. 总验收清单（整个 `hvpp/hv/` 收口项）

1. **边界清零**：消除 §2.1 中 `vm/`、`vmm/`、`mach/` 对 `hv/vmx/*`、`hv/vmx/nested/*`、`hv/host/*` 的越界直接/传递 `#include`。
2. **Stage-2 EPT 纵向合流（首个交付，非终点）**：`vmx::backend::mmu_*` 复用 `vmx::ept` 同一份有状态实现，保持旧入口行为与契约，分别报告模拟与实机结果。
3. **PCI / IOMMU 生产切换（`hvdev`）**：将 `mach/pci_passthrough` 等生产调用链切至 `hvdev`，上层不直接依赖 PCI 私有实现。
4. **VMX 其余能力与 probe 合流**：统一 `probe` 生产调用；`enable_pcpu`/`disable_pcpu`/`cpu_*` 接通 `vmx_session` / `cpu_entry.S` 同一份实现，逐项证明退役 `hvcpu` 旧 C-bank、`hvmem` 旧 backing 生命周期及 `host_pool`/`host_lane`。
5. **SVM 与 Nested / ABI 终态收口**：`svm::backend` 硬件路径合流或明确范围边界；`hv/abi/` 仅保留确有需要的稳定 C/汇编跨边界头。

---

## 7. vCPU 生产切换与旧 C-bank / `host_pool` 退役设计契约（M12 Phase A/B/C）

> 本节作为 v7 之后收口 `hvcpu` 旧 C-bank（`lvs_ops` / `syle_hvcpu_*` / `syle_vcpu_*`）、`host_pool` / `host_lane` 与 `lvh_context` VMCS 页所有权的设计基线，保持 4 类核心抽象与 `hvcpu_slot` 骨架不变。

### 7.1 Phase A：单所有权先收敛，禁止双控制
- **单一 VMCS 所有权**：每个 vCPU 的物理 VMCS 页由 `vmx::backend`（通过注入的 `page_allocator_ops`）单独分配、持有与释放；旧 `lvs_ops` 只能借用同一运行对象，**严禁**保留独立的绑定状态、第二份页所有权或独立释放路径。
- **初次绑定与跨核迁移路径分离，统一发布不变量**：
  - **初次绑定（无旧 pCPU）**：直接在新 pCPU 上完成硬件绑定且确认成功后，方可对外发布绑定。
  - **跨核迁移（通用未固定 `hvcpu` 对象）**：先停止接纳新的 `run` 并排空在途借用 -> 在记录的旧 pCPU 上解除绑定并确认成功后 -> 在新 pCPU 上完成实际绑定并确认成功后 -> 方可发布新绑定；**生产固定归属 BSP/AP** 在首次 `bind_pcpu` 后立即调用 `pin_pcpu(true)` 锁定归属核（固定期间跨核 `bind_pcpu`/`unbind_pcpu` 返回 `busy`，须先撤销固定调度、排空执行并 `pin_pcpu(false)` 后方可迁移，销毁路径 `destroy()` 仍可直接回收）。
- **部分失败、超时回调与隔离重试**：解除、迁移或绑定任一步失败/超时须记录具体完成阶段，`hvcpu_slot` 立即进入仅允许 `hv::destroy_cpu(slot, mem)` 清理重试的隔离态（**未确认不等于已取消**）。隔离期间严禁新的 `run` 或重绑，严禁释放或复用相关物理页；清理重试或复用前必须确认旧回调已退出、已取消且不再执行，或通过等价代际/令牌机制确保迟到回调绝不触及已复用对象。

### 7.2 `smp_ops` 调度边界与 `INVEPT` 解耦
- **SMP 只调度、不拥有 vCPU**：
  - `kick_pcpu` 仅定义为异步通知，不代表目标 vCPU 已停止或操作已完成。
  - `call_on_pcpu` 须明确定义四类语义：**同步确认**、**同核直调路径**、**目标离线**与**超时**；尤其必须区分“确定未执行”与“可能已执行但未确认”，后者严禁按“未执行”直接释放或复用硬件资源。
  - 严禁持有目标回调所需锁等待 `call_on_pcpu` 完成；严禁 `vmx::backend` / `hvcpu` 反向依赖 `host_pool`。
- **`INVEPT` 与 `unbind` 解耦**：不把 `INVEPT` 机械绑定在每次 `unbind` 上。VMCS 解除（`vmclear`）属于单 vCPU 生命周期；EPT 失效（`INVEPT`）属于共享 Stage-2（`hvmem`）映射/回收生命周期，须按实际使用该 Stage-2 根的 pCPU 范围处理，不能用旧 pCPU 上的一次操作替代全量失效。

### 7.3 MSR 切换列表、`hv_xstate` 与 Nested 边界
- **MSR 自动切换列表**：调用方仅向 `hvcpu` 传入逻辑条目，不把临时 slice 地址交给硬件长期持有；硬件实际引用的 MSR 列表存储由 `vmx::backend` 持有并维持有效生命周期，契约须明确可替换时机（非运行态/已排空）、所有权与同步责任。
- **`hv_xstate` 扩展状态**：在 `hv_types.hpp` / `hvcpu` 明确布局版本、能力掩码、固定容量、不支持项（显式返回 `hv_status::unsupported`）以及运行并发规则（仅非运行态可读写）；**不默认所有 pCPU 兼容同一 xstate 集合**，迁移到不兼容目标 pCPU 时必须拒绝而不得先发布成功；替换 `read_extended` / `write_extended` 前须先证明切换前后状态与旧路径等价。
- **Nested VMCS 边界**：明确区分 **L1 可见的虚拟 VMCS 逻辑状态**、**硬件 VMCS shadowing（仅作硬件加速机制，不等同于逻辑状态）** 与 **L0 实际执行使用的 VMCS**，分别定义三者的所有权归属、L1/L2 切换时机以及 vCPU 迁移/销毁时先排空 L2 再回收的顺序，不得假定 backend 持有的单个 VMCS 页自动覆盖全部 Nested 状态。

### 7.4 Phase A / B / C 退出条件与门禁口径
- **Phase A（所有权收敛完成）**：BSP 与 AP 经旧入口和新入口均借用同一 owner，且不存在第二条绑定或释放路径；普通 Host 测试分别覆盖**通用未固定 `hvcpu` 对象的首次绑定、确认后跨核迁移、未确认后的保留与清理重试**，以及**生产固定归属 BSP/AP 经 `pin_pcpu(true)` 锁定后的迁移拒绝与正常销毁回收**。- **Phase B（生产切换）**：**BSP、AP、Nested 三条生产路径**必须实际从 `hvcpu::run(hv_exit&)` 进入 typed backend（不得经 `hvcpu` 包装后仍调用旧 C-bank）；普通 Host 测试分别覆盖绑定、跨核交接、失败隔离保留并重试、状态往返与最终释放。
- **Phase C（退役与门禁锁定，C1/C2/C3 已完成）**：C1 已收敛生产 BSP/AP `pin_pcpu(true)` 并退役 `hvcpu` 旧 Nested hooks、`hv::bind_backend`、`make_ept_mmu`、`run_list`；C2 已物理删除 `host_lane.h` 并退役 `hv::bind_lanes`/`hv_lane_gate`/`vmm::*lane*`；C3 已切断 `runtime_parallel.cpp -> hv/abi/cpu_abi.h -> hv/core/firmware_host_pool.h` 传递依赖，并在 `hv/tests/arch_closure.sh` 中锁定 `vm/*`/`vmm/*`/`hv/hv.hpp`/`hv/abi/cpu_abi.h` 零 `hv/host/*` 与零 `firmware_host_pool.h` 传递依赖门禁及 C1/C2 已退役符号防复活门禁。
- **Phase D（HV 彻底净化，D1/D2 已完成）**：D1 已将 `hvmem` 旧 `physical_backing_ops` 生命周期状态机迁出至 `mach/backing_lifecycle.hpp`，`hvmem` 成为 100% 纯 Stage-2 地址空间所有者；D2 已将 `hvcpu` 全部旧 C-bank 接口与字段（`attach_legacy_bank`/`bind_native`/`bind_architecture`/`state_identity`/`read/write_register`/`write_controls`/`invalidate_exit`/`read_exit`/`read/write_extended`/`backend_read/write_*`/`init`/`run(lvs_ops*)`/`run_with`/`restore_host` 及 `syle_hvcpu_*`/`cpu_control_commit`）迁出至 `vm/vcpu/legacy_bank.hpp` 与 `vm/vcpu/state.cpp`，`hv/hvcpu.hpp` 零 `hv/abi/*` 依赖，`hv/hvcpu.cpp` 仅保留不透明 `syle_lvn_*` C-ABI 访问器与 `lvs_msr_ids` 常量表，并在 `hv/tests/arch_closure.sh` 锁定 D1/D2 防复活门禁。
- **门禁与报告口径**：`experiments/efi-make/` 下的历史实验性子目标（`linux-first-exit-recovery.mk`、`managed-guest.mk`）不作为发布强制门禁；真实硬件验证结果单独分项报告，不以 Host/TCG 替代。

### 7.5 终态收敛对齐说明（`hv/full_convergence_next`）
- **`hvcpu` Nested L2 显式入口**：在保持 4 类核心抽象（`hv` / `hvmem` / `hvcpu` / `hvdev`）与 `hvcpu_slot` 骨架不变的前提下，`hvcpu` 显式提供类型化 Nested L2 硬件交接入口；VMCS 同步入口接收 `hv_nested_l2_ctx` 状态快照（`sync_nested_l2_vmcs_ctx`），并配合 `enter_nested_l2`、`drain_nested_l2`、`get_nested_l2_state`、`clear_nested_l2_vmcs`、`invalidate_nested_ept` 与 `nested_l2_active`，由 `umach.cpp` 统一调度，替代已退役的旧 `hv/abi/nested_ops.h` 与 C-bank hooks。
- **PCI / IOMMU（`hvdev`）接入口径**：`hvpp/hv/hvdev.{hpp,cpp}` 与 `hvpp/vmm/devmgr.{hpp,cpp}` 编入核心库，`mach/umach.cpp` 注入 `host_ops.iommu` / `host_ops.pci_cfg` 并经 `hvdev` 绑定 `devmgr` 后端与停机 `host_dma_disable()` 清理（真实 VT-d / PCI-DMA 硬件仍未验证）。
- **AMD SVM 软件与硬件口径**：`hvpp/hv/svm/svm_nested_engine.{hpp,cpp}` 作为纯 C++20 独立软件嵌套引擎编入核心库并由 Host 测试覆盖（不依赖已退役 `hv/abi/nested_ops.h`）；`hvpp/hv/svm/svm_backend.{hpp,cpp}` 保持 `hv_backend` concept 对齐且硬件入口显式返回 `hv_status::unsupported`，不新增 AMD 真机门禁。
