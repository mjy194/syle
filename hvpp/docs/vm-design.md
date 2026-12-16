# Syle VM 层（`hvpp/vm/`）详细设计与收口规范

> 基线：`mjy194/syle` 分支 `hv_refactor`（`8656aa87b8627fbd9eca9b2a683b848b8f058fcd`，`hvpp/hv/` 收口后），面向 freestanding C++20 bare-metal x86-64 Type-1 Hypervisor。
> 验收口径：采用五分口径——**设计终态 / 代码已编入 / 生产调用链已切换 / 故障注入单测已覆盖 / 真实硬件已验证**。本文档严格区分**现状事实（`8656aa87`）**与**目标态规划**。

## 1. 定位与 7 个独立职责域

`hvpp/vm/` 是 `krnl/hv_host_* -> mach -> vmm -> vm -> hv` 中的纯 Guest 语义层，收口为 **7 个独立职责域**：

1. **`syle::vm`（`vm.{hpp,cpp}`）**：纯 Guest 执行容器，持有各子域实例与固定容量 `vcpu[]` 槽位，负责在 VMM 准入范围内推进执行轮次与 exit 总派发；不拥有 VMM 电源状态机。
2. **`syle::vcpu`（`vm/vcpu/` + `scheduler.{hpp,cpp}`）**：逻辑 vCPU 状态机、寄存器提交（`cpu_commit`）、异常注入（`exc_unit`）、中断注入（`irq_router`）、空闲策略（`idle_pol`）与轮次调度，通过 `syle::hvcpu` 与底层交互。
3. **`syle::vmem`（`vm/vmem/`）**：Guest 物理地址空间视图（GPA region 表、权限、AD 位、`guest_access`、`instruction_fetch`），仅通过 `syle::hvmem` / `hv_mmu_ops` 与注入的窄 `phys_to_virt` 回调操作内存。
4. **`syle::bus` + `vdev`（`vm/bus.{hpp,cpp}` + `vm/devices/`）**：非拥有型 PIO / MMIO / PCI 配置空间路由器、统一 `dev_ops` 契约与虚拟设备模型。
5. **`syle::vclock`（`vm/vclock.{hpp,cpp}`）**：独立虚拟时钟域（Guest TSC/时间源偏移与暂停/恢复）。
6. **`syle::virq`（`vm/irq/`）**：独立虚拟中断控制域（`virq`、`vlapic`、`vtimer`）。
7. **`syle::nested::orchestrator`（`vm/nested/`）**：独立 Nested L1/L2 策略编排域，零 `hv/vmx/*` 与零 `krnl/` 依赖。

## 2. 跨层边界：读写权、依赖方向与失败后所有权

### 2.1 三组核心边界职责划分

| 边界 | `hvpp/vm/` 侧职责与读写权 | `hvpp/hv/` / `vmm` / `krnl` 侧职责与读写权 | 失败后所有权与重试归属 |
| :--- | :--- | :--- | :--- |
| **Guest `vmem` vs 物理 backing / Stage-2** | `vmem` 管理 GPA region 登记表与访问权限，经 `hv_mmu_ops` 调用 Stage-2 映射并经 `phys_to_virt` 访问已映射页；不持有物理页池或 EPT 根所有权。 | `vmm::memmgr` 与 `krnl/hv_host_mem.cpp` 拥有物理页池与 `guest_page_spans`；`hvmem` 拥有 Stage-2 根生命周期。 | 见 §3.2：`vmem` 保留失败登记槽位直至 `try_close()`/`close_regions()` 成功；`krnl` 持有 `hvmem_held` 直至 Stage-2 统一关闭/释放；`vmm::memmgr` + `krnl` 持有隔离 RAM grant 与 span 直至 `reap(1u)` 确认归零。 |
| **Guest `bus`/`vdev` vs 物理 PCI / DMA** | `bus` 为非拥有型路由器；`pci_pt_mapping` 仅做纯 BAR/MSI-X 表洞区间计算；`pt_device` 仅维护 Guest 可见配置/BAR 解码与 `guest_msix[]` 影子表，**严禁持有或解引用宿主 MMIO 指针**。 | `vmm::devmgr` 负责准入与槽位仲裁；`hvdev`/`pci_pt_hw` 与 `krnl/hv_host_pci_vtd.cpp` 拥有物理设备 probe（BAR 仅在探测期局部保存恢复）、VT-d DMA、物理 MSI-X 表及撤销快照字段（`Command`、受控 MSI 字段、`msix_ctl`、`PMCSR`）的保存恢复与撤销。 | Phase 1 物理 DMA/PCI 回滚失败由 `krnl`/`hvdev` 保留物理所有权并阻断 Phase 2/3；Phase 3 `bus::try_close_all()`/`host_block_close()` 失败会标记整体 teardown 失败并保留未关闭设备供重试，但不阻止独立资源（`vmem` / Stage-2 / RAM grant）继续清理；多步注册失败由注册调用方逆序回滚。 |
| **Nested 策略 vs 硬件机制** | `vm/nested/orchestrator` 负责 L1/L2 调度与 exit 注入策略；M4 后目标态不触碰 VMCS 编码与宿主页结构（当前冻结实现仍通过 `l2_vmcs_va` 写入 L2 VMCS revision 并经回调交互，详见 §3.5）。 | `hv/vmx/nested/` 持有影子 VMCS、Shadow EPT 与本地 INVEPT 机制；`krnl/hv_host_nested.cpp` 负责宿主页与回调注入。 | 严格区分两个阶段：Phase 2（`krnl/hv_host_mach.cpp:208–225`）逐核执行 `drain_nested_l2` / `clear_vcpu_l2_vmcs` / `destroy_cpu`，遇失败即停；Phase 3（`:337–339`、`krnl/hv_host_nested.cpp:206–221`）`release_all_l2_vmcs` 仅释放宿主页 backing，失败保有记录供重试，既不代表 L2 仍在运行，也不否定已完成的 vCPU/`hwcpu` 销毁。 |

### 2.2 静态依赖规则（现状 vs M1 目标）
- **允许向下依赖**：`hvpp/hv/hv.hpp`（当前 `vcpu/vcpu.hpp:6` 使用）、`hvpp/hv/hv_types.hpp`、`hvpp/hv/hvcpu.hpp`、`hvpp/hv/hvmem.hpp`、`hvpp/hv/mmu.hpp`、`hvpp/hv/hvdev.hpp`（仅纯接口/值类型）。
- **明文禁止**：`hvpp/hv/abi/*`、`hvpp/hv/host/*`（已退役，由 `hv/tests/arch_closure.sh` 明文禁止）、`hvpp/hv/{vmx,svm,native}/*`、`hvpp/vmm*`、`hvpp/mach/*`、`krnl/*`、全局单例、Guest OS 宏；严禁改名或建转发头规避。
- **门禁现状（M1 已收口）**：`hv/tests/arch_closure.sh` 已拆分为两项独立可执行的检查：(a) **VM 反向依赖禁令与裸机编译检查**：直接从 `hvpp/CMakeLists.txt` 读取并校验全部 **27 个 VM 生产 TU** 与全部 **19 个冻结 VM 头**（5 个 C11 头同时过 C11/C++20，14 个 C++20 头过 C++20），执行 `-MM` 传递依赖检查（断言零 `hv/{vmx,svm,native}/`、`hvpp/vmm`、`hvpp/mach/`、`krnl/` 依赖）并对全部 27 个 VM TU 执行裸机 `-O2` 编译（零静态构造/运行时符号）；(b) **上层正向编译检查**：对 `krnl/hv_host_runtime.hpp`（其 `:7–9` 合法包含 `mach`/`vmm`，不套用 VM 反向依赖禁令）、5 个 C11 与 14 个 C++20 冻结 VM 头及 `krnl/host-tests/pit0.c` 单独验证正向编译通过（其余 `krnl/tests/`、`hvpp/tests/` 由对应 Host 合约脚本覆盖）。注：Windows CMake 构建仍通过 `syle_machine` 向 `syle_hv` 注入 `-DSYLE_WINDOWS_GUEST`（`cmake/uefi_runtime.cmake:88–96`、`hv/CMakeLists.txt:2–4`），本轮保持源码零 OS 宏引用、不改动构建宏注入。

## 3. 失败/回滚/重试状态机（现状事实与目标态）

### 3.1 `bus`（非拥有型）与调用方注册回滚（`bus.hpp:44–82`）
- **多步注册回滚归属**：`bus` 不拥有设备对象；调用方连续调用 `register_pio`/`register_mmio`/`register_pci`/`register_device` 若中途失败，由**调用方**负责按逆序调用 `unregister_*` 回滚已登记条目。
- **`bus::try_close_all()` 失败与重试**：逐个调用生命周期设备的 `try_close()`；失败设备**连同其已登记路由一起保留**在 `bus` 中，成功设备立刻清掉其路由；仅当 `all_ok == true` 时清空仅路由条目。由上层 `krnl_bridge_release_all` Phase 3 重试，直至 `all_ok` 且活跃设备/路由数归零后槽位可满额复用。

### 3.2 `vmem` 失败状态机（按 `vmem.cpp:66–72, 108–133, 178–189, 286–300` 现状）
- **非忙态预检查失败**（`vmem.cpp:67–68, 73–107`）：未占用 `_regions` 槽位，不改变 `_region_failed`；但若**并发重入忙态前置检查失败**（`vmem.cpp:69–72` 及 `remove`/`protect`/`retype`/`close_regions` 对应忙态分支），会直接锁存 `_region_failed = true`。
- **部分映射失败**（`vmem.cpp:108–133`）：`add()` 在调用 `_mmu.map()` 前先占用槽位（`*free = {r, true, false}`）；若中途失败，置 `free->failed = true` 与 `_region_failed = true` 并**保留登记槽位**（不保证映射完整，仅防止 backing 被提前释放）。
- **`remove()` 解除映射或同步失败**（`vmem.cpp:178–189`）：`_mmu.unmap()` 失败或 `_mmu.sync()` 失败均置 `slot.failed = true` 与 `_region_failed = true` 并**保留登记槽位**（不保证映射仍完整有效，仅保留登记直至过期转换排空）。
- **分支清理与回收确认（`krnl/hv_host_mach.cpp:268–335`）**：
  - 若 `mem->failed()` **已锁存**，清理路径**不重放普通 `unmap`**，直接调用 `mem->try_close()`（`close_regions()`），成功后再清 `fw_mapped`/`high_mapped`/`low_mapped`；
  - 若 `mem->failed()` **未锁存**（健康态），才逐段调用 `mem->unmap(...)`，全部卸载后再 `mem->try_close()`；
  - 仅当 `_mmu.try_close()` 返回 `true` 时清空全部 `_regions[]` 并复位 `_region_failed = false`。随后依次确认 `detach_memory`、Stage-2 `hvmem` 统一 `revoke_mmu -> close_managed -> release_managed`（`!hvmem_held && !hvmem_ready`），最后执行 RAM grant `try_free` + `reap(1u)` 并确认无 retained/活动句柄，槽位与物理页方可满额复用。

### 3.3 `pio_retire` 与生产 I/O 提交边界（M2 待验收）
- **三态 `io_status` 与 fail-closed 契约（`hvpp/vm/devices/dev_ops.hpp`、`hvpp/vm/bus.{hpp,cpp}`）**：
  - `enum class io_status : uint8_t { ok = 0, rejected = 1, fault = 2 }`：`rejected` 表示纯静态校验拒绝（未绑定端口、非法宽度、越界访问等，不故障 vCPU、不推进 RIP），`fault` 表示设备/宿主状态损坏或不可恢复失败（锁存 vCPU `mark_faulted()`）。
  - **旧 `bool` 回调 fail-closed**：未迁移至 `pio_tx`/`mmio_tx`/`pio_stage` 的旧 `bool` `dev_ops`（`.pio` / `.mmio`）与旧 `bus_binding`（`port_access` / `passthrough` / `ioapic` / `hpet`）返回 `false` 时，一律收口映射为 `io_status::fault`，严禁误判为 `rejected`。
  - **生产设备绑定（`krnl/hv_host_devs.cpp`、`hvpp/vm/devices/fw_devs.cpp`）**：`kKernelUartOps` 与 PCI 配置地址口 `0xCF8`（`kKernelPciCfgOps`）使用两阶段 `.pio_stage` / `.pio_commit`（仅 `publish == true` 时发布 `g_rt.uart` / `g_rt.pci_cfg_addr`）；`kKernelVirtioBlkOps`、`kKernelPciCfgDataOps`（`0xCFC..0xCFF`，可能即时变更 BAR/端口映射或直通配置）、`kKernelFwCfgOps` 使用单阶段 `.pio_tx`，`kKernelDisplayOps` 使用 `.mmio_tx`；`fw_devs.cpp`（`kPort92Ops`、`kCpuhpAbsentOps`、`kTpmAbsentOps`）使用 `.pio_tx`/`.mmio_tx`（非法访问返回 `rejected`）。
- **按 I/O 类型的生产提交与故障边界（`hvpp/vm/vcpu/vcpu.cpp`）**：
  - **标量 PIO**：优先走 `bus.pio_stage` → `_hw->set_regs(regs)`（`can_advance_rip` 校验 `rip + len` 防回绕）→ `bus.pio_finish(staged, publish)`；`rejected` 仅撤销暂存而不推进 RIP；`fault` 或 `set_regs` 失败撤销暂存并锁存 `mark_faulted()`。
  - **字符串 PIO（`count != 0` 与 `count == 0`）**：`INS` 经 `prepare_write_gva` 预校验目标 GVA；初始 `_hw->set_regs(regs)` 失败一律视为硬件寄存器状态不确定并立即 `mark_faulted()`（不回滚）；步进中 `bus.pio_tx` 返回 `io_status::rejected` 时干净回滚 `saved_regs`（不锁存 `mark_faulted()`，仅当恢复 `saved_regs` 失败才锁存 `mark_faulted()`）；`bus.pio_tx` 返回 `io_status::fault` 时直接锁存 `mark_faulted()`（不回滚）。
  - **MMIO（含 `MOVS` 预校验与 `count == 0` `REP`）**：`MOVS` 先经 `prepare_write_gva` 预校验目标 GVA；`count == 0` 的 `REP STOS`/`REP MOVS` 走 `commit_after_io()`（`hw.set_regs` 失败返回 `mmio_tx_status::fatal` 并锁存 `mark_faulted()`）；非零 MMIO 区分 `rejected`（不推进 RIP）与 `fault`（锁存 `mark_faulted()`）。
  - **PCI 配置空间（`0xCF8`/`0xCFC..0xCFF`）**：`0xCF8` 地址锁存走两阶段 `.pio_stage`/`.pio_commit`，`0xCFC..0xCFF` 数据访问走单阶段 `.pio_tx`；非法宽度/对齐/跨界（含 `0xCF9..0xCFB`）返回 `io_status::rejected`，未使能配置周期、非 0 号总线、非 0 功能或空槽探测返回全 1 与 `io_status::ok`，已认领设备（`virtio_blk` 或直通设备 `pt_device::handle_cfg_rw`）处理失败返回 `io_status::fault`。

### 3.4 `pt_device` 普通 BAR 与 MSI-X 表洞区分契约（`pt_device.cpp:132–148, 183–185`）
- **MSI-X 表洞拦截（`pt_device.cpp:144–181`）**：由 `pt_device` 在纯 Guest 影子表 `guest_msix[]` 内直接处理，不依赖 `ops.bar_mmio_rw`；非 4 字节/未对齐访问或越界 entry 按表洞语义直接返回 `true`（读越界返回 masked 状态），写有效 entry 后若绑定了 `ops.sync_irqs` 则触发中断重同步。
- **普通 BAR MMIO 访问（`pt_device.cpp:183–185`）**：覆盖 1/2/4/8 字节宽度与 BAR 边界校验；若 `!ops.bar_mmio_rw` 必须 fail-closed 返回 `false`，否则委托 `ops.bar_mmio_rw` 执行物理访问。两者不得混写为同一失败契约。

### 3.5 Nested 编排边界（现状事实 vs 后续目标态）
- **现状（`8656aa87` 事实）**：`hvpp/vm/nested/orchestrator.hpp:33–94` 与 `orchestrator.cpp:7–63, 108–120` 虽已做到零 `hv/vmx/*` 与零 `krnl/*` 头文件依赖，但内部仍直接硬编码 Intel VMCS 字段编码（如 `0x4000u`、`0x201au`）、原始 VMX Exit Reason 编号（`19u..27u, 50u, 53u`）及 VMX instruction-info 位域解码，且在 `nested_vcpu_orchestrator` 成员中直接持有 `l2_vmcs_hpa`/`l2_vmcs_va` 宿主页句柄（`orchestrator.hpp:75–78`，并经 `l2_vmcs_va` 写入 L2 VMCS revision，`orchestrator.cpp:505–513`），同时通过 `nested_backend_ops` 调用 20 余个细粒度 `vmcs_*`/`alloc_page`/`gva_to_gpa` 回调。**M1–M4 阶段保持其既有接口与调用链不变，仅冻结零反向依赖，不将其纳入 M1–M4 生产改动范围**。
- **后续目标态（M4 后独立收敛，不在本次 M1–M4 里程碑内实施）**：
  - **`vm/nested` 仅管理 4 项与硬件厂商无关的 L1/L2 语义与策略**：(1) L1/L2 嵌套运行状态机（普通 L1 态 / 嵌套开启态 / L2 待进入态 / L2 运行态及暂停/销毁收敛）；(2) Guest 可见嵌套能力策略裁剪（向 L1 暴露与屏蔽哪些嵌套特性，而非透传物理能力）；(3) L2 VM-Exit 归属裁决（由 L0 处理还是反射给 L1）及与 `vcpu`、`virq`/`vlapic`、`vclock`/`vtimer` 的跨子域联动；(4) 复用 `vmem`/`hvmem` 语义协调嵌套内存访问与翻译刷新。
  - **应下沉回 `hv/vmx/nested`（及未来 `hv/svm/nested`）与 `krnl` 的职责**：VMCS/VMCB 字段编码、原始 Exit Reason 映射、指令操作数解码、`l2_vmcs` 宿主页分配/释放及碎粒度 `vmcs_*` 操作均应封装在底层，对外仅向 `vm/nested` 暴露高层“能力查询 / 规范化操作 / 进入与退回 L2 / 排空清理”原语。

## 4. `hvpp/vm/` 全部 116 个文件规范化扫描清单

> 说明：本表通过**规范化 `#include` 路径解析 + 精确路径边界匹配**重扫仓库生成（已消除子串误报，并覆盖 `tests/`）。`experiments/` 历史快照不计入活跃引用（本次规范化扫描在 `experiments/` 中：`bus.cpp` (1 处), `guest_control.cpp` (1 处), `irq/virq.cpp` (1 处), `irq/vlapic.cpp` (1 处), `irq/vtimer.cpp` (1 处), `scheduler.cpp` (1 处), `vclock.cpp` (1 处), `vcpu/vcpu.cpp` (1 处), `vm.cpp` (1 处)）。原标为“零直接命中待核验”的 **25 个文件**经全仓逐项核验确认为零引用死文件，已在 **M1 退役删除**并纳入 `hv/tests/arch_closure.sh` 退役禁止列表（`hvpp/vm/` 现存 **91 个**活跃文件；下表保留 116 行审计台账）。

### 4.1 顶层容器、调度、时钟与控制（26 个文件）

| 文件 | 构建入口 | 生产/VM 内调用方 | 活跃测试引用 | 目标动作与说明 | 阶段 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `ap_instruction_route.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `bsp_clock.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `bus.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh` | **保留核心**：非拥有型统一 syle::bus 实现 | M2 |
| `bus.hpp` | 无 | `hvpp/vm/bus_binding.hpp`, `hvpp/vm/devices/fw_devs.cpp`, 等4处 | `hvpp/tests/dev_bus.cpp` | **保留核心**：非拥有型统一 syle::bus 接口 | M2 |
| `bus_binding.hpp` | 无 | `hvpp/vm/bus.cpp` | `hvpp/tests/dev_bus.cpp` | **合流收口**：合并入 bus.hpp 或收窄为 bus 唯一绑定头 | M2 |
| `entry_adapters.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `exception_handler.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **合流收口**：与 vcpu/exc_unit.hpp 合流（同步 hvpp/CMakeLists.txt） | M3 |
| `exception_handler.h` | 无 | `hvpp/vm/exception_handler.cpp` | 无 | **合流收口**：与 vcpu/exc_unit.hpp 合流（先保兼容头再切调用方） | M3 |
| `external_irq.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/linux_host_contracts.sh`, `krnl/tests/pic_master_04_glue.sh` | **合流收口**：与 vcpu/irq_router.{hpp,cpp} 合流（同步 hvpp/CMakeLists.txt） | M3 |
| `external_irq.h` | 无 | `hvpp/vm/devices/pic/pic_master_04_glue.h`, `hvpp/vm/external_irq.cpp` | `hvpp/tests/vmm_mach.cpp`, `krnl/tests/linux_external_irq.c` | **合流收口**：与 vcpu/irq_router.{hpp,cpp} 合流 | M3 |
| `firmware_routes.def` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `guest_control.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh`, 等4处 | **评估收窄**：收窄实现（同步 hvpp/CMakeLists.txt 与 guest_control.sh） | M3 |
| `guest_control.h` | 无 | `hvpp/vm/guest_control.cpp`, `hvpp/vm/scheduler.hpp`, 等4处 | `krnl/tests/guest_control.c`, `tests/virtio_ro/nmi_guard_path_test.c`, `tests/virtio_ro/nmi_probe_layout.c` | **评估收窄**：仅留 VM 控制值类型；须同步核对 krnl/tests 与 tests/virtio_ro 引用 | M3 |
| `guest_wait.cpp` | 无 | 无 | `krnl/tests/guest_wait.sh` | **合流收口**：与 vcpu/idle_pol.hpp 合流（同步更新测试脚本） | M3 |
| `guest_wait.h` | 无 | `hvpp/vm/devices/pic/pic04_runtime.h`, `hvpp/vm/guest_wait.cpp` | `krnl/host-tests/guest_wait.c` | **合流收口**：与 vcpu/idle_pol.hpp / scheduler 合流（保 krnl/tests/guest_wait.sh） | M3 |
| `l1_latency_monitor.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `l1_latency_monitor.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **归位/保留**：归入 nested 或纯统计辅助（零宿主依赖） | M3 |
| `legacy_disk_runtime.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `scheduler.cpp` | `hvpp/CMakeLists.txt` | 无 | `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh`, `tests/virtio_ro/managed_bounded_controller.sh`, 等7处 | **保留核心**：vCPU 轮次调度器实现 | M3 |
| `scheduler.hpp` | 无 | `hvpp/vm/scheduler.cpp`, `hvpp/vm/vm.hpp` | 无 | **保留核心**：vCPU 轮次调度器接口 | M3 |
| `uefi_control_state.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vclock.cpp` | `hvpp/CMakeLists.txt` | 无 | `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh`, `tests/virtio_ro/nmi_guard_candidate.sh` | **保留核心**：独立职责域 syle::vclock 实现 | M3 |
| `vclock.hpp` | 无 | `hvpp/vm/vclock.cpp`, `hvpp/vm/vm.hpp` | 无 | **保留核心**：独立职责域 syle::vclock 接口 | M3 |
| `vm.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh`, 等8处 | **保留核心**：syle::vm 主容器实现 | M1/M3 |
| `vm.hpp` | 无 | `hvpp/mach/mach.hpp`, `hvpp/vmm.hpp`, 等3处 | `hvpp/tests/irq_subsystem.cpp` | **保留核心**：syle::vm 主容器接口 | M1/M3 |
| `vm_profile.h` | 无 | `hvpp/vm/devices/firmware_fwcfg.h` | 无 | **保留核心**：显式 Guest 配置值类型（零 OS 宏） | M1 |

### 4.2 逻辑 vCPU 子系统（17 个文件）

| 文件 | 构建入口 | 生产/VM 内调用方 | 活跃测试引用 | 目标动作与说明 | 阶段 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `vcpu/cpu_commit.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vcpu/cpu_commit.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/cpu_model.hpp` | 无 | `hvpp/vm/vcpu/vcpu.hpp` | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/events.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/events.h` | 无 | `hvpp/vm/exception_handler.h`, `hvpp/vm/vcpu/events.cpp` | `hvpp/tests/vmm_mach.cpp` | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/exc_unit.hpp` | 无 | `hvpp/vm/vcpu/idle_pol.hpp`, `hvpp/vm/vcpu/vcpu.hpp` | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/firmware_gp_history.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vcpu/idle_pol.hpp` | 无 | `hvpp/vm/vcpu/vcpu.hpp` | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/instructions.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/irq_router.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vcpu/irq_router.hpp` | 无 | 无（原引用方已于 M1 退役） | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/microcode_model.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vcpu/microcode_model.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/policy.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vcpu/policy.h` | 无 | `hvpp/vm/vcpu/cpu_commit.h`, `hvpp/vm/vcpu/microcode_model.h`, 等3处 | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/vcpu.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh` | **保留核心**：syle::vcpu 域核心文件 | M3 |
| `vcpu/vcpu.hpp` | 无 | `hvpp/vm/nested/orchestrator.hpp`, `hvpp/vm/vcpu/vcpu.cpp`, 等4处 | 无 | **保留核心**：syle::vcpu 域核心文件 | M3 |

### 4.3 虚拟内存、虚拟中断与 Nested 编排（15 个文件）

| 文件 | 构建入口 | 生产/VM 内调用方 | 活跃测试引用 | 目标动作与说明 | 阶段 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `irq/virq.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `irq/virq.hpp` | 无 | `hvpp/vm/irq/virq.cpp`, `hvpp/vm/vcpu/vcpu.cpp`, 等3处 | `hvpp/tests/irq_subsystem.cpp` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `irq/vlapic.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `irq/vlapic.hpp` | 无 | `hvpp/vm/irq/virq.hpp`, `hvpp/vm/irq/vlapic.cpp`, 等3处 | `hvpp/tests/irq_subsystem.cpp` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `irq/vtimer.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/guest_control.sh`, `krnl/tests/host_console.sh` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `irq/vtimer.hpp` | 无 | `hvpp/vm/irq/virq.hpp`, `hvpp/vm/irq/vtimer.cpp`, 等3处 | `hvpp/tests/irq_subsystem.cpp` | **保留核心**：独立职责域 syle::virq（LAPIC/IOAPIC/Timer） | M3 |
| `nested/orchestrator.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **保留核心**：独立职责域 syle::nested::orchestrator（零 hv/vmx/* 依赖） | M1 |
| `nested/orchestrator.hpp` | 无 | `krnl/hv_host_nested.cpp`, `hvpp/vm/nested/orchestrator.cpp` | 无 | **保留核心**：独立职责域 syle::nested::orchestrator（零 hv/vmx/* 依赖） | M1 |
| `vmem/guest_access.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **保留核心**：syle::vmem 域核心文件 | M1 |
| `vmem/guest_access.hpp` | 无 | `krnl/hv_host_runtime.hpp`, `hvpp/vm/vmem/guest_access.cpp` | 无 | **保留核心**：syle::vmem 域核心文件 | M1 |
| `vmem/instruction_fetch.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `vmem/mem_region.hpp` | 无 | `hvpp/vm/vmem/vmem.hpp` | 无 | **保留核心**：syle::vmem 域核心文件 | M1 |
| `vmem/vmem.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **保留核心**：syle::vmem 域核心文件 | M1 |
| `vmem/vmem.hpp` | 无 | `hvpp/vm/vcpu/vcpu.hpp`, `hvpp/vm/vm.hpp`, 等4处 | `hvpp/tests/ept_regions.cpp` | **保留核心**：syle::vmem 域核心文件 | M1 |
| `vmem/vmem_ad.hpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |

### 4.4 虚拟设备与总线适配（58 个文件）

| 文件 | 构建入口 | 生产/VM 内调用方 | 活跃测试引用 | 目标动作与说明 | 阶段 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `devices/acpi_tables.cpp` | `hvpp/CMakeLists.txt` | 无 | 无 | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/acpi_tables.h` | 无 | `krnl/hv_host_runtime.hpp`, `hvpp/vm/devices/acpi_tables.cpp`, 等3处 | 无 | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/dev_ops.hpp` | 无 | `hvpp/vm/bus.hpp`, `hvpp/vm/devices/fw_devs.hpp` | 无 | **保留核心**：统一 vdev 接口契约 | M2 |
| `devices/disk_exit_adapter.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/firmware_fwcfg.h` | 无 | `krnl/hv_host_runtime.hpp` | `krnl/tests/firmware_fwcfg.c`, `krnl/tests/firmware_fwcfg_no_blobs.c` | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/fw_devs.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/fw_devs.hpp` | 无 | `hvpp/mach/mach.cpp`, `krnl/hv_host_runtime.hpp`, 等3处 | `hvpp/tests/dev_bus.cpp` | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/fwcfg_state.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/legacy_adapters.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/legacy_dispatch.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/legacy_isa.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **合流收口**：保留纯 ISA 实现（同步 hvpp/CMakeLists.txt 与测试） | M4 |
| `devices/legacy_isa.h` | 无 | `hvpp/vm/devices/legacy_isa.cpp` | `hvpp/tests/vm_pio_devices.cpp` | **合流收口**：保留纯 ISA 辅助，M2 已迁移活跃测试至 `vm_pio_devices.cpp`；M4 去 legacy 命名 | M4 |
| `devices/legacy_runtime.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **合流收口**：被 vm 内部引用；随 M2/M4 设备收口吸收 | M4 |
| `devices/linux_port80.h` | 无 | 无 | `krnl/host-tests/linux_port80.c` | **清理更名**：仅测试引用；去 OS 命名并同步更新测试 | M4 |
| `devices/pci_pt_access.h` | 无 | 无 | `krnl/tests/pci_pt_string.c` | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/pci_pt_mapping.cpp` | 无 | 无 | `krnl/tests/pci_pt.sh` | **保留核心**：pci_pt_mapping 实现（pci_pt.sh） | 已收口 |
| `devices/pci_pt_mapping.h` | 无 | `hvpp/vm/devices/pci_pt_mapping.cpp` | `hvpp/tests/pci_pt_mapping.cpp` | **保留核心**：纯 BAR 范围分配/重叠校验/MSI-X 表洞拆分策略 | 已收口 |
| `devices/pci_serial.h` | 无 | 无 | `krnl/tests/firmware_console.c` | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/pic/masked.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pic/masked.h` | 无 | `hvpp/vm/devices/legacy_isa.h`, `hvpp/vm/devices/pic/masked.cpp`, 等3处 | `hvpp/tests/vmm_mach.cpp`, `hvpp/tests/vm_pio_devices.cpp` | **合流精简**：M2 已退役 `firmware_pic_mask.c` 并迁移至 `vm_pio_devices.cpp`；M4 合流至 `devices/pic/pic.{hpp,cpp}` | M4 |
| `devices/pic/master.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/pic_irq5.sh`, `krnl/tests/pic_master_04.sh`, 等4处 | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pic/master.h` | 无 | `hvpp/vm/devices/legacy_isa.h`, `hvpp/vm/devices/pic/master.cpp`, 等3处 | `krnl/host-tests/pic_master_04.c`, `krnl/tests/pic_irq5.c` | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pic/pic04_runtime.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/pic/pic04_runtime.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pic/pic_master_04_glue.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/pic_master_04_glue.sh` | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pic/pic_master_04_glue.h` | 无 | `hvpp/vm/devices/pic/pic04_runtime.h`, `hvpp/vm/devices/pic/pic_master_04_glue.cpp` | `krnl/host-tests/pic_master_04_glue.c` | **合流精简**：合流至统一 devices/pic/pic.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pio_adapters.h` | 无 | 无 | 无 | **已退役（M2）**：删除 `pio_adapters.h` 及 8 个旧 C 测试；新迁移的 UART/PIC/`lpd_domain` 覆盖归入 `hvpp/tests/vm_pio_devices.cpp`（由 `hv/tests/vm_io_contracts.sh` 执行），与已退役的 PIT2（`pit/channel2.cpp` 于 M1 退役、`linux_pit2.c` 于 M2 退役）及旧宿主机时钟（`hv/linux_host_clock.h` 于 M1 前退役、`linux_host_clock_domain.c` 于 M2 退役）分账统计 | M2（已完成） |
| `devices/pio_retire.hpp` | 无 | 无 | `hvpp/tests/pio_retire.cpp` | **保留核心**：两阶段字节 PIO 退休契约（现状仅测试调用，M2 评估接入生产标量路径） | M2 |
| `devices/pio_router.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/pit/channel0.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/pit0.sh` | **合流精简**：合流至统一 devices/pit/pit.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pit/channel0.h` | 无 | `hvpp/vm/devices/legacy_isa.h`, `hvpp/vm/devices/pit/channel0.cpp` | `krnl/host-tests/pit0.c` | **合流精简**：合流至统一 devices/pit/pit.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/pit/channel2.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/pit/channel2.h` | 无 | 无（`pit/channel2.cpp` 已于 M1 退役、`pio_adapters.h` 已于 M2 退役） | 无（`linux_pit2.c` 已于 M2 退役） | **合流精简**：M4 评估并入 `devices/pit/pit.{hpp,cpp}` 或清理 | M4 |
| `devices/ps2.h` | 无 | `hvpp/vm/devices/ps2_aux.h` | `krnl/tests/firmware_windows_ps2.c` | **合流精简**：合流至统一 devices/ps2/i8042.{hpp,cpp}（同步 krnl/tests） | M4 |
| `devices/ps2_aux.h` | 无 | `hvpp/vm/devices/ps2_controller.h` | 无 | **合流精简**：合流至统一 devices/ps2/i8042.{hpp,cpp}（同步 krnl/tests） | M4 |
| `devices/ps2_controller.h` | 无 | 无 | `krnl/tests/firmware_windows_ps2.c` | **合流精简**：合流至统一 devices/ps2/i8042.{hpp,cpp}（同步 krnl/tests） | M4 |
| `devices/ps2_runtime.h` | 无 | 无 | `krnl/tests/firmware_windows_ps2.c` | **合流精简**：合流至统一 devices/ps2/i8042.{hpp,cpp}（同步 krnl/tests） | M4 |
| `devices/pt_device.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/pci_pt.sh` | **已收口保留**：纯 PCI 直通设备实现（hvpp/CMakeLists.txt + pci_pt.sh） | 已收口 |
| `devices/pt_device.hpp` | 无 | `krnl/hv_host_runtime.hpp`, `hvpp/vm/devices/pt_device.cpp` | `hvpp/tests/pt_device.cpp` | **已收口保留**：纯 PCI 直通设备模型（冻结接口，已验证 1/2/4/8B BAR 与 MSI-X 表洞） | 已收口 |
| `devices/ramfb_config.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **保留/合流**：按统一 vdev 契约收口（同步更新调用方与测试） | M4 |
| `devices/retiring_io.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/rtc.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/uart/model.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh`, `krnl/tests/linux_host_contracts.sh` | **合流精简**：合流至统一 devices/uart/uart.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/uart/model.h` | 无 | `krnl/hv_host_runtime.hpp`, `hvpp/vm/devices/pci_serial.h`, 等5处 | `krnl/tests/linux_uart.c` | **合流精简**：合流至统一 devices/uart/uart.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/uart/runtime.cpp` | `hvpp/CMakeLists.txt` | 无 | `hv/tests/arch_closure.sh` | **合流精简**：合流至统一 devices/uart/uart.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/uart/runtime.h` | 无 | `hvpp/vm/devices/legacy_isa.h`, `hvpp/vm/devices/uart/runtime.cpp` | `hvpp/tests/vm_pio_devices.cpp` | **合流精简**：M2 已退役 `linux_uart_runtime.c` 并迁移至 `vm_pio_devices.cpp`；M4 合流至 `devices/uart/uart.{hpp,cpp}` | M4 |
| `devices/uart/runtime_internal.h` | 无 | `hvpp/vm/devices/uart/runtime.cpp` | 无 | **合流精简**：合流至统一 devices/uart/uart.{hpp,cpp}（同步 CMake 与 krnl/tests） | M4 |
| `devices/virtio_blk/access.h` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/virtio_blk/backend.cpp` | `hvpp/CMakeLists.txt` | 无 | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/backend.h` | 无 | `hvpp/vm/devices/virtio_blk/backend.cpp`, `hvpp/vm/devices/virtio_blk/rw_backend.h`, 等3处 | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/rw_backend.cpp` | 无 | 无 | `krnl/tests/virtio_rw.sh` | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/rw_backend.h` | 无 | `hvpp/vm/devices/virtio_blk/rw_backend.cpp`, `hvpp/vm/devices/virtio_blk/rw_transport.h` | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/rw_transport.cpp` | 无 | 无 | `krnl/tests/virtio_rw.sh` | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/rw_transport.h` | 无 | `hvpp/vm/devices/virtio_blk/rw_transport.cpp`, `hvpp/vm/devices/virtio_blk/work.h` | `krnl/tests/virtio_rw.c` | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/transport.cpp` | `hvpp/CMakeLists.txt` | 无 | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/transport.h` | 无 | `krnl/hv_host_runtime.hpp`, `hvpp/vm/devices/virtio_blk/transport.cpp` | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |
| `devices/virtio_blk/work.cpp` | 无 | 无 | 无 | **已退役（M1）**：全仓核验零构建/生产/测试引用，已在 M1 删除并纳入 `hv/tests/arch_closure.sh` 退役禁止列表 | M1（已完成） |
| `devices/virtio_blk/work.h` | 无 | 无（原引用方已于 M1 退役） | 无 | **合流精简**：合流为 transport + block 两对核心文件（同步 CMake 与测试） | M4 |

## 5. M1 开工前置冻结项与分阶段里程碑（退出标准）

### M1 开工前冻结项
- **公开与内核兼容头冻结清单**：
  - 核心域公开头：`vm.hpp`, `vm_profile.h`, `vcpu/vcpu.hpp`, `vmem/vmem.hpp`, `vmem/guest_access.hpp`, `bus.hpp`, `vclock.hpp`, `irq/virq.hpp`, `irq/vlapic.hpp`, `irq/vtimer.hpp`, `nested/orchestrator.hpp`, `devices/dev_ops.hpp`, `devices/pio_retire.hpp`。
  - `krnl/hv_host_runtime.hpp:14–26` 现用设备头：`devices/acpi_tables.h`, `devices/firmware_fwcfg.h`, `devices/fw_devs.hpp`, `devices/pt_device.hpp`, `devices/uart/model.h`, `devices/virtio_blk/transport.h`。
  - 过渡测试兼容头：凡 §4 中存在 `krnl/tests/`、`krnl/host-tests/`（如 `krnl/tests/pit0.sh:7` 编译的 `krnl/host-tests/pit0.c`）、`tests/virtio_ro/`、`hvpp/tests/` 引用的头，在对应里程碑完成测试迁移前保持兼容。

### 分阶段里程碑（每阶段独立合入 `hv_refactor`）
- **M1（归属与依赖收口——严格不改资源生命周期与 Guest 可见行为）**：
  - 范围：按 §2.2 拆分两项独立检查——(a) 将 `hv/tests/arch_closure.sh` 的 `-MM` 反向依赖禁令检查与裸机 `-O2` 编译从当前 3 个 `-MM` 样本 / 22 个 VM TU 扩展至 `hvpp/CMakeLists.txt` 全部 **27 个 VM 生产 TU** 与全部冻结 VM 头（区分 C11 与 C++20 适用语言/配置），新增 `hv/native/`、`vmm`、`mach` 禁令；(b) 对正向使用冻结 VM 头的上层入口（`krnl/hv_host_runtime.hpp`、`krnl/tests/`、`krnl/host-tests/`、`tests/virtio_ro/`、`hvpp/tests/`）单独执行正向编译校验（不套用 VM 反向依赖禁令）。对 §4 中 25 项零直接命中候选逐项核验全配置后再决定保留或清理；若需约束 `SYLE_WINDOWS_GUEST` 构建注入则单独核对各配置编译命令。
  - 退出标准：以下可执行门禁矩阵零行为变更全绿，且 Dot 独立静审通过后快进推送：
    1. **CMake/GNU-EFI**：4 个公开预设（`CMakePresets.json`：`linux-default`、`linux-nested`、`windows-4vcpu-nested`、`runtime-smp-nested`）+ 显式 `-D` 非预设配置（含真 Runtime OFF + M2 OFF `-DSYLE_UEFI_RUNTIME=OFF -DSYLE_M2=OFF`、`-DSYLE_UEFI_RUNTIME=ON -DKERNEL_DEBUG=ON -DNESTED=ON`、`-DSYLE_UEFI_RUNTIME=ON -DWINDOWS=OFF -DHOST_PARALLEL=ON`；均需 GNU-EFI 路径，`SYLE_UEFI_RUNTIME=ON` 配置另需匹配的 OVMF 输入）；
    2. **Make**：冻结构建矩阵为 `all`、`smoke`、`faults`、`ring3` 四项（保留 `linux-first-exit-recovery`、`managed-guest` 豁免）；普通构建只覆盖 `all`、`smoke` 和 Ring3-0，不代表专用故障镜像及其余 Ring3 变体内核已验证；
    3. **Host 合约与架构测试**：`sh krnl/tests/linux_host_contracts.sh`（聚合 `hv/tests/arch_closure.sh`、`hv/tests/hv_core_design.sh`、19 个 `krnl/tests/*.sh` 含 `pci_pt.sh`/`pit0.sh`、2 个 C-ABI 模型测试、4 个 `user/mgmt/tests/*.sh`、`guest/linux-baseline/test.sh`）+ `hvpp/tests/` 单测及 `tests/virtio_ro/` 下其余活跃独立脚本（如 `bounded_span.sh`；仅删除用户确认退役的 `tests/virtio_ro/run.sh`，并排除仍引用已退役头的历史失效入口 `krnl/tests/firmware_boot_debug.c`、`krnl/tests/firmware_windows_ps2.c`）；
    4. **QEMU 冒烟**：TCG/OVMF 硬门禁为 `smoke`（`efi/tests/smoke.sh`，退出码 33 及启动标记）与 `Ring3-0`（`efi/tests/ring3.sh` 首项 `ring3-0`，退出码 33；完整 `efi/tests/ring3.sh` 中的 `ring3-1..4` 仅作按需扩展，不纳入本次冻结硬门禁；LSan 因默认 `detect_leaks=0` 与真实硬件项仍单列为未验证）。
- **M2（`bus`、`vdev` 与 I/O 提交边界收口——待验收）**：
  - 范围：按 §3.3 完成 `io_status` 三态契约与旧 `bool` fail-closed 收口、`krnl/hv_host_devs.cpp` 生产 UART 两阶段 `pio_stage`/`pio_commit` 及 `virtio_blk`/`pci_cfg`/`fw_cfg`/`display` 的 `pio_tx`/`mmio_tx` 切换、`vcpu.cpp` 标量/字符串 PIO（含初始 `set_regs` 失败 `mark_faulted()`）与 MMIO（含 `MOVS` 预校验与零计数 `REP`）边界收口；退役 `pio_adapters.h` 与 8 个旧 C 测试，新增普通验证 `hvpp/tests/vcpu_io_normal.cpp`、`hvpp/tests/vm_pio_devices.cpp` 与 `hv/tests/vm_io_contracts.sh`（分账统计新增 UART/PIC/`lpd_domain` 覆盖与已退役 PIT2/旧宿主机时钟）。
  - 门禁分账：普通 Host 入口验证正常提交和设备干净拒绝；本候选不随附定向边界及专用故障测试，其门禁仍未验证。不用普通测试替代，也不把未运行项计为通过。
  - 退出标准：全部 I/O 路径契约明确且 ASan/UBSan 故障单测覆盖，全量门禁通过并推送。
- **M3（`vcpu` / 异常 / 中断 / 等待 / 时钟合流）**：
  - 范围：合流 `exception_handler`、`external_irq`、`guest_wait`，收窄 `guest_control`（同步更新 `hvpp/CMakeLists.txt` 与全部 `krnl/tests`/`tests/virtio_ro`）。
  - 退出标准：单一路径无双份状态，全量门禁通过并推送。
- **M4（设备模型精简与去 OS/Legacy 命名）**：
  - 范围：按 §4.4 精简 `pic`、`pit`、`ps2`、`uart`、`virtio_blk`、`fw_devs`，去除 `linux_port80.h` 与 `legacy_*` 命名并同步迁移受影响测试。
  - 退出标准：设备重置/失败回滚单测全覆盖，全量门禁通过并推送。
