# Syle HV 层（`hvpp/hv/`）详细设计与收口终态规范

> 基线：`mjy194/syle` 分支 `hv_refactor`（`602f1a32ede8f9a4bd395cff74a6e7bbcabd82dd`，M10 后），面向 freestanding C++20 bare-metal x86-64 Type-1 Hypervisor。
> 验收口径：本文档区分“设计终态”、“代码已编入”、“生产调用链已切换”与“真实硬件已验证”；不以文件数量作为收口判据，而以能力矩阵与边界/调用者清单清零或明确保留为准。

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

### 2.1 调用方边界矩阵（正式允许列表 vs 过渡入口 vs 禁止依赖）

| 调用方 | 正式入口允许列表（Allow-List） | 过渡入口（需逐项证明退役） | 禁止的生产依赖（严禁新增，现存必须整改） |
| :--- | :--- | :--- | :--- |
| **`vmm` / `vmm::memmgr` / `vmm::devmgr`** | `hv::init_backend<Backend>`, `shutdown_backend`, `enable_on_cpu`, `disable_on_cpu`, `make_cpu`, `make_cpu_as`, `destroy_cpu`, `hvmem::init/destroy/map/unmap/protect/flush`, `hvdev::probe/quiesce_and_reset/bind_iommu/unbind_iommu/read_bar/configure_msix`, `hv_types.hpp` | `hv::bind_lanes`, `bind_lane_access`, `reset_lanes`, `hv::bind_backend`, `make_ept_mmu`, `hvmem` 旧 `physical_backing_ops` 生命周期、`hv/abi/cpu_abi.h`（`hvpp/vmm_cpu.cpp`） | 直接 `#include` `hv/vmx/*`（除 `vmx::backend` 模板实参注入）、`hv/svm/*`、`hv/host/*` 内部实现 |
| **`vm` / `vm::vcpu` / `vm::vmem`** | `hvcpu` 统一虚接口（`bind_pcpu`, `unbind_pcpu`, `get/set_regs`, `get/set_sregs`, `get/set_msr`, `set_controls`, `inject_event`, `request_irq_window`, `run(hv_exit&)`, `vcpu_id`, `bound_pcpu`, `backend_vendor`, `quarantined`）、`hvmem` 只读/Stage-2 接口、`hv_types.hpp` | `hvcpu` 旧 C-bank（`bind_native`, `bind_architecture`, `read/write_register`, `write_controls`, `run(lvs_ops*)`, `run_list`, `restore_host`）、`hvcpu` Nested hooks（`bind_nested`, `handle_virt_exit`, `handle_virt_msr`, `quiesce_nested`, `release_nested`）、`hv::read_lane`/`write_lane`/`enter_lane`、`hv/abi/*` | 直接 `#include` `hv/{vmx,svm,host}/*` 与 `hv/vmx/nested/*` 已清零（`hv_access.h`/`runtime_parallel.cpp`/`vm/vcpu/state.h` 切至 `hv/abi/cpu_abi.h`，`ap_runtime.cpp`/`runtime_parallel.cpp`/`nested/orchestrator.{h,cpp}` 切至 `hv/abi/nested_ops.h`，`vmem/vmem.{hpp,cpp}` 切至 `hv/abi/mmu.hpp`，`vmem/firmware_ram_access.cpp` 切至 `hv/abi/page_allocator.h`，由 `arch_closure.sh` 静态门禁强制校验 `vm/vmem/*` 零 `hv/host/*` 与 `hv/hv.hpp` 传递依赖）；**过渡传递依赖保留**：`runtime_parallel.cpp -> hv/abi/cpu_abi.h -> hv/core/firmware_host_pool.h -> host_pool_resources/reference_clock`（待 `host_pool` 随 `vm/vcpu` 迁移退役后消除） |
| **`mach`（机器装配）** | 通过 `host_ops` 向下注入平台回调（`page_allocator_ops`, `clock_ops`, `smp_ops`, `iommu_ops`, `pci_cfg_ops`），通过 `vmm` / `umach` 装配 | `hv/abi/cpu_abi.h`, `hvmem` 旧 `physical_backing_ops`、`mach/umach.cpp`（唯一 `vmx_backend.hpp` 注入点：向 `vmm::init_hv_backend<vmx::backend>(host_ops)` 注入真实 `pages`/`smp` 回调并保留 `vmx_backend_ops()` 供 exit dispatcher） | 直接 `hv/host/*` 与其余 `hv/vmx/*` 引用已清零（`firmware.cpp`/`firmware_machine.cpp`/`umach.cpp` 切至 `hv/abi/cpu_abi.h` 与 `hv/abi/page_allocator.h`，`umach_runtime.cpp` 切至 `hv/abi/nested_ops.h`，`mach_mem.cpp`/`pci_passthrough.cpp`/`firmware_mem_binding.hpp` 已全部清零 `hv/vmx/*`，由 `arch_closure.sh` 仅放行 `mach/umach.cpp`） |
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
| **vCPU 软件状态 (`cpu_init/destroy`, `get/set_regs/sregs/msr`, `set_controls`, `inject_event`, `request_irq_window`)** | `hvcpu_impl<Backend>` -> `Backend::cpu_*` 共享 VMCS/VMCB 状态 | **是（VMX 绑定态同步）**（已绑定 pCPU 时同步写入 VMCS，解绑态缓存并于 `cpu_bind` 刷入；非 6 个基本 MSR 仍 `unsupported`） | **否**（生产走 `hvcpu` 旧 C-bank） | **否** | 与 VMCS 硬件状态合流，不保留独立影子副本 |
| **vCPU 硬件绑定与执行 (`cpu_bind`, `cpu_unbind`, `cpu_run`)** | `hvcpu_impl<Backend>` -> `Backend::cpu_*` 共享 `vmx_session` / `cpu_entry.S` | **是（VMX 传输接通）**（`cpu_bind/unbind` 复用 `vmx_region_initialize` / `vmx_vmcs_select` / `vmclear+invept`，`cpu_destroy` 传播 VMCS 页释放失败并隔离保留重试，`cpu_run` 经已注册 `enter`/`vmread` 解码 exit；未注册传输仍返回 `unsupported`） | **部分**（生产 `vmm::bind_cpu`/`close_cpu` 已闭环接入 `hv::make_cpu`/`destroy_cpu` 与 `hvcpu_slot`，并绑定至 `firmware_mem_binding._stage2` 执行 `lvs_run`/`syle_hvcpu_run`；底层 VMCS 页所有权从 `lvh_context`/`ap.page` 向 `cpu_bind`/`cpu_run` 迁移及旧 C-bank 退役待下一步完成） | **否** | 接通同一份 VMCS 绑定与 VM-entry/exit 实现；旧 C-bank 按调用者清零后退役 |
| **PCI 直通与 IOMMU (`hvdev`)** | `hvdev`（整合 `pci_pt_hw` + `host_ops.iommu`） | **是**（已编入核心构建，`host_dma_flush_iotlb` 接通真实 DRHD `vtd_inv_context_and_iotlb`；`pci_pt.sh` 与 `host_dma_lifecycle.sh` 全量通过） | **是（VT-d）**（`mach/pci_passthrough.cpp` 已切至 `hvdev` 并经 `iommu_ops` 绑定/逆序解绑全部低/高端 Guest RAM 范围、执行真实 BDF 级 `host_dma_flush_iotlb` 与失败隔离重试，`mach/vm/vmm` 已清零 `pci_pt_hw.h` 依赖；C11 `host_dma_lifecycle.sh` 仅保留 `#else` 切片回归） | **否** | 切换生产调用链经 `hvdev`，移除 `mach` 对 `host/pci_pt_hw.h` 的直接依赖 |
| **AMD SVM (`svm::backend`)** | `svm::backend`（NPT + VMCB） | 仅骨架与 concept 对齐 | **否** | **否** | 未接通真实硬件前保持显式 `unsupported`，留总验收清单 |

---

## 4. Nested 虚拟化与宿主服务归属切分

### 4.1 Nested 虚拟化（按机制 vs 策略，不按文件名整片挪）
- **留在 `hv` 厂商后端**：L1/L2 VMCS 影子状态（`vmx_nested_vmcs_state`）、Shadow EPT / Sparse EPT / AD 位跟踪（`nested_ept*`, `vmx_nested_shadow_ept`）、本地 `invept` 刷新、SVM VMCB 嵌套引擎（`svm_nested_engine`）及单次硬件指令/操作数读写原语。
- **归属 `vm` / `mach`**：何时推进 L2、exit 注入 L1 还是 L0 拦截、L1/L2 调度与 AP 协同编排（`vm/nested/orchestrator.h`、`umach_runtime`）。

### 4.2 宿主服务归属（`host_ops` 注入 vs `hv` 内部保留）
- **由 `mach` / `krnl` 通过 `host_ops` 向下注入**：
  - `page_allocator_ops`（物理页分配/释放，替代上层直调 `host/page_resources.*`）。
  - `clock_ops`（参考时钟/TSC 标定，替代 `host_clock_hv` / `reference_clock` 对上层泄漏）。
  - `smp_ops`（pCPU 标识与跨核 IPI/INVEPT 同步，替代上层直调 `host_mp` / `host_parallel`）。
  - `iommu_ops`（DMA 映射/解绑/IOTLB 刷新）与 `pci_cfg_ops`（PCI 配置空间读写）。
- **留在 `hv` 内部**：物理 CPU 缓存/错误恢复汇编原语（`native/cache_ops.hpp`, `native/host_fault.S`）。
- **过渡遗留（待退役，不通过换目录算收口）**：`host/host_pool.*`、`host/host_lane.h`、`hv::bind_lanes` 属于旧执行通道兼容层，随 `vm/vcpu` 迁入 `hvcpu` 统一接口而退役。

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
3. **PCI / IOMMU 生产切换（`hvdev`）**：将 `mach/pci_passthrough` 等生产调用链切至 `hvdev`，移除上层对 `host/pci_pt_hw.h` 的直接依赖。
4. **VMX 其余能力与 probe 合流**：统一 `probe` 生产调用；`enable_pcpu`/`disable_pcpu`/`cpu_*` 接通 `vmx_session` / `cpu_entry.S` 同一份实现，逐项证明退役 `hvcpu` 旧 C-bank、`hvmem` 旧 backing 生命周期及 `host_pool`/`host_lane`。
5. **SVM 与 Nested / ABI 终态收口**：`svm::backend` 硬件路径合流或明确范围边界；`hv/abi/` 仅保留确有需要的稳定 C/汇编跨边界头。
