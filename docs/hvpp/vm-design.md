# VM 与设备

[系统架构](../ARCHITECTURE.md) · [硬件执行](hv-classes.md) · [验证](../TESTING.md)

## 1. VM 层的六个职责域

`hvpp/vm/` 负责来宾执行语义。VMM 管理生命周期，HV 管理硬件执行。VM 层按以下六个职责域组织。

1. **`syle::vm`（`vm.{hpp,cpp}`）**：纯 Guest 执行容器，持有各子域实例与固定容量 `vcpu[]` 槽位，负责在 VMM 准入范围内推进执行轮次与 exit 总派发；不拥有 VMM 电源状态机。
2. **`syle::vcpu`** 通过 `syle::vp` 执行一轮来宾代码，处理寄存器提交、中断注入和退出分派。`vm` 通过 `scheduler` 选择目标并路由 INIT/SIPI。目标 `vcpu` 保存待处理的 SIPI 向量，在获得执行准入后安装。
3. **`syle::vmem`** 维护 GPA 区域和访问权限，通过 `domain::slat_view` 操作映射。`guest_access` 负责来宾地址访问。
4. **`syle::bus` + `vdev`（`vm/bus.{hpp,cpp}` + `vm/devices/`）**：非拥有型 PIO / MMIO / PCI 配置空间路由器、统一 `dev_ops` 契约与虚拟设备模型。
5. **`syle::vclock`（`vm/vclock.{hpp,cpp}`）**：独立虚拟时钟域（Guest TSC/时间源偏移与暂停/恢复）。
6. **`syle::virq`（`vm/irq/`）**：独立虚拟中断控制域（`virq`、`vlapic`、`vtimer`）。

嵌套 VMX 执行归 HV 所有，VM 与内核的协作边界见 §3.5。

## 2. 所有权与调用方向

VM 通过 [公开接口](../../include/hv/)借用硬件执行与内存视图，向上通过回调请求平台服务。VMM 掌握对外生命周期、物理页授权和设备准入。VM 不直接引用内核、VMM 或私有 VMX 实现。宿主物理 PCI、VT-d 和 DMA 由内核管理。

## 3. 失败/回滚/重试状态机（现状事实与目标态）

### 3.1 非拥有型总线与注册回滚（`bus.hpp`、`bus.cpp`）
- **PC 固件注销顺序**。在 [内核拆除](../../krnl/hv_host_mach.cpp) 中，先调用 [pc_firmware::unregister_from](../../hvpp/vm/devices/pc_firmware.cpp) 解除 PIO 和 MMIO 路由，再关闭总线并复位固件。仅清空总线会使固件保留原有注册位，阻止下一次创建。
- **多步注册回滚归属**：`bus` 不拥有设备对象；调用方连续调用 `register_pio`/`register_mmio`/`register_pci`/`register_device` 若中途失败，由**调用方**负责按逆序调用 `unregister_*` 回滚已登记条目。
- **`bus::try_close_all()` 失败与重试**：逐个调用生命周期设备的 `try_close()`；失败设备**连同其已登记路由一起保留**在 `bus` 中，成功设备立刻清掉其路由；仅当 `all_ok == true` 时清空仅路由条目。由上层 `krnl_bridge_release_all` Phase 3 重试，直至 `all_ok` 且活跃设备/路由数归零后槽位可满额复用。

### 3.2 `vmem` 失败状态机（`vmem/vmem.cpp`）
- **非忙态预检查失败**：未占用 `_regions` 槽位，不改变 `_region_failed`；但若**并发重入忙态前置检查失败**（包括 `remove`、`protect`、`retype` 和 `close_regions` 的忙态分支），会直接锁存 `_region_failed = true`。
- **部分映射失败**：`add()` 在调用 `_mmu.map()` 前先占用槽位（`*free = {r, true, false}`）；若中途失败，置 `free->failed = true` 与 `_region_failed = true` 并**保留登记槽位**（不保证映射完整，仅防止 backing 被提前释放）。
- **`remove()` 解除映射或同步失败**：`_mmu.unmap()` 失败或 `_mmu.sync()` 失败均置 `slot.failed = true` 与 `_region_failed = true` 并**保留登记槽位**（不保证映射仍完整有效，仅保留登记直至过期转换排空）。
- **分支清理与回收确认（`krnl_bridge_release_all`）**：
  - 若 `mem->failed()` **已锁存**，清理路径**不重放普通 `unmap`**，直接调用 `mem->try_close()`（`close_regions()`），成功后再清 `fw_mapped`/`high_mapped`/`low_mapped`；
  - 若 `mem->failed()` **未锁存**（健康态），才逐段调用 `mem->unmap(...)`，全部卸载后再 `mem->try_close()`；
  - 仅当 `_mmu.try_close()` 返回 `true` 时清空全部 `_regions[]` 并复位 `_region_failed = false`。随后依次确认 `detach_memory`、Stage-2 `domain::slat` 统一 `revoke_mmu -> close_managed -> release_managed`（`!slat_held && !slat_ready`），最后执行 RAM grant `try_free` + `reap(1u)` 并确认无 retained/活动句柄，槽位与物理页方可满额复用。

### 3.3 `pio_retire` 与生产 I/O 提交边界（M2 待验收）
- **三态 `io_status` 与 fail-closed 契约（`hvpp/vm/devices/dev_ops.hpp`、`hvpp/vm/bus.{hpp,cpp}`）**：
  - `enum class io_status : uint8_t { ok = 0, rejected = 1, fault = 2 }`：`rejected` 表示纯静态校验拒绝（未绑定端口、非法宽度、越界访问等，不故障 vCPU、不推进 RIP），`fault` 表示设备/宿主状态损坏或不可恢复失败（锁存 vCPU `mark_faulted()`）。
  - **旧 `bool` 回调 fail-closed**：未迁移至 `pio_tx`/`mmio_tx`/`pio_stage` 的旧 `bool` `dev_ops`（`.pio` / `.mmio`）与旧 `bus_binding`（`port_access` / `passthrough` / `ioapic` / `hpet`）返回 `false` 时，一律收口映射为 `io_status::fault`，严禁误判为 `rejected`。
  - **生产设备绑定（`hvpp/mach/host_devs.cpp`、`hvpp/mach/host_pci_vtd.cpp`、`hvpp/vm/devices/fw_devs.cpp`）**：`kKernelUartOps`、PCI 配置地址口 `0xCF8`（`kKernelPciCfgOps`）与 `kKernelFwCfgOps`（`0x510..0x51b`）均使用两阶段 `.pio_stage` / `.pio_commit`（仅 `publish == true` 时发布寄存器与 DMA 写回，DMA 写回失败则锁存 fail-closed 故障）；`kKernelVirtioBlkOps`、`kKernelPciCfgDataOps`（`0xCFC..0xCFF`，可能即时变更 BAR/端口映射或直通配置）使用单阶段 `.pio_tx`，`kKernelDisplayOps` 与 `kKernelPtBarMmioOps` 使用 `.mmio_tx`；`fw_devs.cpp`（`kPort92Ops`、`kCpuhpAbsentOps`、`kTpmAbsentOps`）使用 `.pio_tx`/`.mmio_tx`（非法访问返回 `rejected`）。
- **按 I/O 类型的生产提交与故障边界（`hvpp/vm/vcpu/vcpu.cpp`）**：
  - **标量 PIO** 收到 `hv_io_kind::pio` 时，`step_on` 先调用 `bus::pio_stage`，再通过 `_hw->complete_io` 提交一次性 I/O 凭据。若有暂存操作，`pio_finish` 仅在设备和 CPU 均成功时发布。干净拒绝保留 RIP，设备故障或提交失败锁存 `mark_faulted()`。没有凭据的兼容路径通过 `_hw->set_regs` 提交寄存器。
  - **字符串 PIO（`count != 0` 与 `count == 0`）**：`INS` 经 `prepare_write_gva` 预校验目标 GVA；初始 `_hw->set_regs(regs)` 失败一律视为硬件寄存器状态不确定并立即 `mark_faulted()`（不回滚）；步进中 `bus.pio_tx` 返回 `io_status::rejected` 时干净回滚 `saved_regs`（不锁存 `mark_faulted()`，仅当恢复 `saved_regs` 失败才锁存 `mark_faulted()`）；`bus.pio_tx` 返回 `io_status::fault` 时直接锁存 `mark_faulted()`（不回滚）。
  - **MMIO（含 `MOVS` 预校验与 `count == 0` `REP`）**：`MOVS` 先经 `prepare_write_gva` 预校验目标 GVA；`count == 0` 的 `REP STOS`/`REP MOVS` 走 `commit_after_io()`（`hw.set_regs` 失败返回 `mmio_tx_status::fatal` 并锁存 `mark_faulted()`）；非零 MMIO 区分 `rejected`（不推进 RIP）与 `fault`（锁存 `mark_faulted()`）。
  - **PCI 配置空间（`0xCF8`/`0xCFC..0xCFF`）**：`0xCF8` 地址锁存走两阶段 `.pio_stage`/`.pio_commit`，`0xCFC..0xCFF` 数据访问走单阶段 `.pio_tx`；非法宽度/对齐/跨界（含 `0xCF9..0xCFB`）返回 `io_status::rejected`，未使能配置周期、非 0 号总线、非 0 功能或空槽探测返回全 1 与 `io_status::ok`，直通设备 `pt_device::handle_cfg_rw` 默认拒绝未纳入 `save_cfg`/`restore_cfg` 白名单的配置写并返回 `io_status::rejected`，宿主设备不可访问或 `virtio_blk` 失败返回 `io_status::fault`。

### 3.4 `pt_device` 普通 BAR 与 MSI-X 表洞/PBA 区分契约（`pt_device.cpp`、`pci_pt_mapping.cpp`）
- **MSI-X 表洞与 PBA 拦截**：统一复用 `pci_pt_mapping`（`pci_pt_msix_mmio_access`）执行整段跨度重叠判定与只读 PBA 拦截；合法表洞读写在纯 Guest 影子表 `guest_msix[]` 内完成并在需要时触发 `ops.sync_irqs` 返回 `io_status::ok`，非法宽度、未对齐或跨界访问返回 `io_status::rejected`。
- **普通 BAR MMIO 访问**：覆盖 1/2/4/8 字节宽度、对齐与 BAR 边界校验（静态非法返回 `io_status::rejected`）；若 `!ops.bar_mmio_rw` 或物理访问失败必须 fail-closed 返回 `io_status::fault`，否则返回 `io_status::ok`。两者与配置写白名单（仅放行 `Command`、`Status` W1C、虚拟化 `BAR`、受管 `MSI`/`MSI-X` 与 `PMCSR`）共同对齐物理 `save_cfg`/`restore_cfg` 逆序恢复面（`PMCSR -> MSI-X -> MSI -> Command`）。

### 3.5 嵌套 VMX 的执行边界

- **VM** 通过 `vcpu::nested_sink` 接收能力查询回调，处理来宾可见的 CPUID 和 MSR。`hv/tests/arch_closure.sh` 禁止恢复旧的 `vm/nested/orchestrator.{hpp,cpp}`。
- **HV** 在 [vp_nested.cpp](../../hvpp/hv/vmx/vp_nested.cpp) 中实现嵌套执行。`vmx::vp::nested_ctx` 保存 VMCS12、VMCS02 记账、EPT02 缓存和定时器状态。外层 `vmx::vp` 分派 L1 指令、编程 VMCS02、捕获并处理 L2 退出。已消费的退出以 `exit_reason::none` 返回 VM。详见 [VMX 所有权说明](hv-classes.md)。
- **内核** 通过 `vmx::backend::attach_nested` 注入时钟、来宾内存和 VMCS02 背页分配回调。`krnl_bridge_release_all` 先完成逐核清理，随后才调用 `krnl_nested_release_all_l2_vmcs` 释放背页。

## 4. 按现象排查设备

| 现象 | 检查入口 | 需要确认的事实 |
|---|---|---|
| UEFI 停在设备发现 | [平台装配](../../hvpp/vm/devices/pc_firmware.cpp)、[ACPI](../../hvpp/vm/devices/acpi_tables.cpp) | 表中公布的地址、IRQ 和 CPU 拓扑与实际注册的设备一致 |
| 计时或中断没有进展 | [固件设备](../../hvpp/vm/devices/fw_devs.cpp)、[LAPIC](../../hvpp/vm/irq/vlapic.cpp) | 分开检查来宾时间推进、待处理中断、屏蔽位和 vCPU 唤醒。一次寄存器写成功不能证明中断已送达 |
| 来宾能发现磁盘但读写失败 | [VirtIO 传输](../../hvpp/vm/devices/virtio_blk/transport.cpp)、[请求后端](../../hvpp/vm/devices/virtio_blk/backend.cpp) | 检查队列配置、描述符范围与方向、磁盘边界、完成状态及通知顺序 |
| 暂停、销毁后重建失败 | [宿主装配与清理](../../krnl/hv_host_mach.cpp)、[域清理](hv-classes.md) | 暂停保留状态。销毁后检查未释放的 DMA、VMCS、块设备、页映射和内存授权 |

## 5. PCI 直通

1. [VMM 设备管理器](../../hvpp/vmm/devmgr.cpp)区分宿主保留设备和可分配设备，选择来宾槽位。
2. [映射策略](../../hvpp/vm/devices/pci_pt_mapping.cpp)检查 BAR 范围、重叠和 MSI-X 表区。[来宾设备](../../hvpp/vm/devices/pt_device.cpp)维护可见配置及 MSI-X 影子状态，普通 MMIO 通过宿主回调访问。
3. [物理设备适配](../../krnl/hv_host_pci_vtd.cpp)管理 VT-d、DMA 和中断。撤销时先静默设备并解绑 DMA，再释放背页。失败时保留所有权供重试。
