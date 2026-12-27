# Syle 全仓库盘点与新版架构及自动化门禁设计方案

[返回文档首页](README.md) · [系统架构](ARCHITECTURE.md) · [验证指南](TESTING.md) · [开发约束](../AGENTS.md)

> **文档定位与状态**：本方案基于 `hv_refactor` 分支（基准提交 `13e2848`）的实际源码与命令实测结果编写，**仅作设计评审与拍板依据，不包含任何生产代码、CMake 或门禁脚本改动**。待团队评审确认后，按第二章第 4 节的 Phase 路线图分批以小 PR 落地。
>
> **核心架构决策（已拍板）**：**取消独立的 `mach`（Machine）层，最终生产架构收敛为 `krnl` → `vmm` → `vm` → `hv` 四层**——原 `hvpp/mach/mach.{hpp,cpp}` 中的 `syle::machine` 归并至 `vmm` 层作为内部 VM 装配与逆序拆解机制；原 `hvpp/mach/umach.{hpp,cpp}` 冗余中间桥接与事务状态机予以移除，配置与宿主桥接直接收口至 `krnl` ↔ `vmm` 边界。第一章如实记录当前 `hv_refactor` 存在 `hvpp/mach/` 的实测现状；第二章与第三章统一对齐四层稳态与退场过渡期方案。

---

## 执行摘要与实测基线

在对 `mjy194/syle`（`hv_refactor` 分支）执行全量目录盘点、CMake 目标梳理、`g++ -MM` 传递依赖图提取、以及 57 个 freestanding C++20 编译单元（TU）的 `-O2` 实测编译后，核心基线数据如下：

| 审计维度 | 当前实测值（`hv_refactor` @ `13e2848`） | 主要风险 / 痛点 |
|---|---|---|
| 仓库规模 | 19 个顶层目录、约 1,346 个文件、约 17.5 万行代码 | 核心生产主干与 `experiments/`（196 文件）、`ms01/`（38,782 行快照）、`host/` 等外围资产混处顶层 |
| `hvpp/` 生产资产 | 41 个 `.cpp` + 1 个 `.S` + 69 个 `.h/.hpp` | `hvpp/vm/devices/pci_pt_mapping.cpp` 游离于 `hvpp/CMakeLists.txt`（仅列 41 项含 1 个 `.S`）及门禁之外 |
| `hv/` 目录定位 | 仅剩 1 个 5 行桥接 `CMakeLists.txt` + 12 个测试脚本 | 与 `hvpp/` 长期并存，承载 `syle_hv` 定义与核心门禁脚本，命名与职责割裂 |
| `krnl/hv_host_*` 胶水层 | 6 个 `.cpp`（4,681 行）+ 3 个 `.hpp`（702 行） | 全局单例 `g_rt`/`g_host` 穿透引用 186 次；0/6 纳入 `arch_closure.sh` 的 freestanding `-O2` 校验 |
| `.data` 段静态初始化膨胀 | **88,440 B**（57 个 freestanding TU 合计） | `krnl/hv_host_mach.cpp` 占 **63,488 B**，`krnl/hv_host_smp.cpp` 占 **24,944 B**，`hvpp/hv/vmx/ept.cpp` 占 **8 B** |
| Guest OS 宏隔离 | `hvpp/` 源码 0 处，但 CMake `INTERFACE` 泄漏 | `cmake/uefi_runtime.cmake` 将 `SYLE_WINDOWS_GUEST` 等挂在 `syle_machine INTERFACE`，经 `hv/CMakeLists.txt` 注入 `syle_hv` |
| 现有门禁覆盖盲区 | `hvpp/vm/` 头文件仅覆 20/31（64.5%）；非 VM 头文件 0/38 | 硬编码文件名/数量（`len(vm_tus) != 19`），不校验 `.data` 段，不校验 CMake 编译参数宏泄漏 |

---

## 第一章：全仓库资产盘点与现状诊断

### 1.1 全仓库目录分级盘点

仓库当前共有 **19 个顶层目录**与 8 个顶层配置文件（`AGENTS.md`、`CMakeLists.txt`、`CMakePresets.json`、`dev.sh` 及 `.clang-*`/`.gitignore`）。以下按**核心生产主干**、**构建与验证基础设施**、**外围/实验/历史快照目录**三类逐项盘点（数据采集自 `hv_refactor` @ `13e2848`）。

#### A. 核心生产主干（7 个顶层目录）

| 目录 | 文件数 | 总行数 | 核心子目录与文件构成 | 当前职责与活跃度 | 建议处置策略 |
|---|---:|---:|---|---|---|
| `hvpp/` | 136 | 41,528 | 生产代码：`hv/`（35）、`vm/`（51）、`vmm/`（5）、`mach/`（4）、`support/`（12）、顶层（4）；单测：`tests/`（24） | **核心 C++20 虚拟化主干**，极高活跃度 | **保留并收口为三层（配合 `krnl` 构成四层）**：将顶层 `vmm.*`/`vmm_memory.cpp`、`pci_pt_policy.h` 归位 `hvpp/vmm/`；**拆解并退场 `hvpp/mach/`**（`mach.{hpp,cpp}` 归并入 `hvpp/vmm/`，`umach.{hpp,cpp}` 消解并收口至 `krnl` ↔ `vmm` 边界）；补全 `pci_pt_mapping.cpp` 归属 |
| `krnl/` | 398 | 37,543 | 生产代码：顶层 `hv_host_*`（9）+ 链接脚本/ASL（3）、`arch/`（4）、`boot/`（7）、`cpu/`（7）、`devices/`（31）、`io/`（7）、`mem/`（2）、`paging/`（3）、`user/`（3）；测试：`tests/`（265）、`host-tests/`（57） | **Ring 0 裸机内核与宿主机平台胶水层**，极高活跃度 | **保留并拆分收口**：将 6 个 `hv_host_*.cpp` 收口为纯上下文透传胶水层（可选迁入 `krnl/hv_host/` 子目录），剥离 `.data` 膨胀与全局单例 |
| `include/` | 29 | 2,068 | `include/hv/`（4 个 C++20 公共头文件）、`include/krnl/`（5 个内核公共头）、`include/syle/`（20 个 C/ABI 公共头） | **跨模块公共契约与冻结 C/C++ ABI 边界**，高活跃度 | **保留并强化**：作为各层唯一合法对外公共头根目录，与新版正面依赖矩阵强绑定 |
| `hv/` | 13 | 880 | 仅 `hv/CMakeLists.txt`（5 行）+ `hv/tests/*.sh`（12 个脚本） | **历史遗留壳目录**，仅桥接 `syle_hv` 目标和存放架构/契约测试脚本 | **收口合并后移除目录**：`syle_hv` 定义并入 `hvpp/CMakeLists.txt`，测试脚本迁入 `hvpp/tests/` 或 `tests/arch/`，彻底消除 `hv/` 与 `hvpp/` 双名并存 |
| `efi/` | 221 | 10,940 | `efi/CMakeLists.txt`、`efi/src/`（EFI 加载器）、`efi/scripts/`、`efi/tests/`（102 `.sh` + 74 `.py`） | **UEFI 阶段 0 启动器与顶层镜像组装子工程**，高活跃度 | **保留**：生产源码（`efi/src/`）与大量镜像回归脚本（`efi/tests/`）边界清晰，保持独立子工程 |
| `boot/` | 19 | 1,454 | `boot.c`、`config.c`、`firmware_io.c`、`kernel_elf.{c,h}`、`boot.cfg`、`tests/`（13） | **EFI 加载器与内核交接策略层**（ELF 校验、配置解析、内存图重试），中活跃度 | **保留**：职责单一且已通过 `include/syle/boot*.h` 解耦 |
| `user/` | 37 | 1,569 | `user/mgmt/`（含 `firmware_manual.c`、`firmware_lifecycle_entry.S`、`main.S`、`link.ld` 与测试） | **Ring 3 交互式与自动化管理程序**，中高活跃度 | **保留**：严格限定通过 `include/syle/guest_control.h` 系统调用 ABI 与内核交互 |

> **注**：仓库当前不存在独立的 `common/` 顶层目录（历史上分散的通用原语已分别沉淀至 `include/syle/` 与 `hvpp/support/`，仅在 `host/common/` 下保留了宿主驱动专用的 2 个 C 文件）。

#### B. 构建、文档与验证基础设施（5 个顶层目录）

| 目录 | 文件数 | 总行数 | 核心构成 | 当前职责与活跃度 | 建议处置策略 |
|---|---:|---:|---|---|---|
| `cmake/` | 18 | 751 | `Freestanding.cmake`、`CheckFreestanding.cmake`、`uefi_runtime.cmake`、`krnl_policy.cmake`、`efi_image.cmake`、`efi_tests.cmake`、`host_tests.cmake`、`guest_experiments.cmake`、`tests/`（7） | **全局 CMake 构建策略、Freestanding 校验与测试注册中心**，高活跃度 | **保留并升级**：修复 `syle_machine INTERFACE` 宏泄漏，新增元数据导出与同源门禁集成 |
| `docs/` | 26 | 3,223 | `README.md`、`ARCHITECTURE.md`、`TESTING.md`、`hvpp/`（2）、`krnl/`（1）、`m2/`（2）、`experiments/m2-snapshots/`（18） | **项目主文档与历史实验记录**，高活跃度 | **保留**：作为架构与门禁同源校验的文档落点；`docs/experiments/` 明确标记为只读历史档案 |
| `tools/` | 29 | 2,179 | 日志/串口/性能分析脚本（`analyze_*.py`、`vm_perf.py`、`boot_perf.py`）、裸机 USB 刷写脚本与对应 Python 单测 | **开发辅助、性能采集与真机部署工具链**，中活跃度 | **保留**：不参与内核编译，维持独立脚本目录 |
| `tests/` | 169 | 8,570 | 独立主机侧测试集合（如 `virtio_ro/`、协议/设备模型测试） | **跨模块与独立设备回归测试**，中活跃度 | **保留并定期清理**：明确与 `krnl/tests/`、`hvpp/tests/` 的分工，清理历史废弃用例 |
| `host-tests/` | 4 | 76 | `linux_vcpu_cr.c`、`linux_vcpu_event.c`、`linux_vcpu_msr.c`、`linux_vcpu_policy.c` | **早期 4 个极简 vCPU 宿主单测**（最近提交停留在 `624fd98`，早于近期架构大改） | **收口合并**：合入 `hvpp/tests/` 或 `tests/` 后移除顶层 `host-tests/`，避免与 `krnl/host-tests/` 混淆 |

#### C. 外围、实验与历史快照目录（7 个顶层目录）

| 目录 | 文件数 | 总行数 | 核心构成 | 当前职责与活跃度 | 建议处置策略 |
|---|---:|---:|---|---|---|
| `host/` | 17 | 663 | `common/vmx_session.{c,h}`、`linux/`（6）、`windows/`（5）、`tests/`（3） | **Linux/Windows 宿主内核驱动单核 VMX 自检路径**（不启动 Guest），低活跃度 | **明确隔离或归档**：不得与 `hvpp/hv/vmx/` 混用；若仍需真机驱动自检，保留为 `EXCLUDE_FROM_ALL` 独立外围工程并在文档中明确与主干解耦 |
| `m2/` | 14 | 1,158 | `build.py`、`run.py`、`check_manual.py`、`debug.sh`、`boot.cfg`、`windows/`（9） | **M2 来宾运行器与构建封装**（`dev.sh` 调用入口，含源码拷贝与覆写逻辑），中高活跃度 | **保留但收口覆写机制**：逐步消除 `m2/build.py` 拷贝源码树并局部覆写 `m2/platform/` 的隐式行为，统一走标准 CMake Presets |
| `guest/` | 31 | 1,041 | `firmware-probe/`、`linux-baseline/`、`linux-rebuild/`、`simple/`、`uart/`、`uefi-disk/` | **测试用最小 Guest 镜像与基线构建脚本**，中活跃度 | **保留（外围测试资产）**：明确归类为测试夹具，不纳入内核依赖闭包 |
| `experiments/` | 196 | 21,943 | `m2-snapshots/`（149）、`smp/`（19）、`m4-linux-kvm/`（11）、`l1-smp/`（7）、`m6-smp/`（4）、`m5-multi-vm/`（3）、`legacy/`/`pmu-probe/`/`xstate-probe/`（各 1） | **阶段性实验代码与历史快照**；注意 `cmake/uefi_runtime.cmake:140` 在 `DOMAIN_PROBE=ON` 时直接引用 `experiments/m4-linux-kvm/domain-guest.S` | **分级归档/移除**：将仍被生产选项引用的 `domain-guest.S` 迁入 `krnl/tests/` 或 `guest/`；其余 149 个 `m2-snapshots/` 及已完成里程碑实验归档或移至独立分支/tag |
| `ms01/` | 9 | 38,782 | `board-source-snapshot.json`、`board-v22-snapshot.json`、`scenario-*.json`、`build_coverage.py`、`run.py`、`runtime_fingerprint.py`、`tests/`（2） | **MS01 阶段硬件板级快照与场景覆盖脚本**（2 个大 JSON 快照占近 3.8 万行），低活跃度 | **归档**：与当前 `hv_refactor` 核心构建解耦，建议归档至独立历史仓库/release 附件或 `archive/`，避免污染代码检索与仓库体积 |

---

### 1.2 重构未收口遗留问题清单（源码实证）

结合源码静态分析、符号检查与编译实测，梳理出以下 **6 大类尚未收口的架构债与断点**：

#### 问题 1：目录命名并存、VMM 分散与构建清单遗漏
1. **`hv/` 与 `hvpp/` 并存**：`hv/` 已无任何 C/C++ 源码，仅剩 5 行 `hv/CMakeLists.txt`（通过 `add_subdirectory("${hvpp}" ...)` 创建 `syle_hv`）及 12 个测试脚本，导致 `include/hv/`、`hv/`、`hvpp/hv/` 三个同名/近名路径并存。
2. **`hvpp/vmm` 结构分裂**：VMM 主体 `hvpp/vmm.hpp`、`hvpp/vmm.cpp`、`hvpp/vmm_memory.cpp` 散落在 `hvpp/` 根目录，而资源管理器 `hvpp/vmm/memmgr.{hpp,cpp}`、`hvpp/vmm/devmgr.{hpp,cpp}` 与 `hvpp/vmm/cpu_pool.hpp` 在 `hvpp/vmm/` 子目录；此外 `hvpp/pci_pt_policy.h` 孤立在 `hvpp/` 根目录（仅被 `hvpp/vmm/devmgr.cpp` 引用）。
3. **生产源码遗漏构建清单与门禁**：
   - 磁盘上 `hvpp/vm/` 存在 **20 个 `.cpp` 文件**，但 `hvpp/CMakeLists.txt` 仅列出了 **19 个**——**`hvpp/vm/devices/pci_pt_mapping.cpp` 未加入 `hvpp/CMakeLists.txt`**。
   - `hv/tests/arch_closure.sh:218` 硬编码 `if len(vm_tus) != 19:` 且只从 `hvpp/CMakeLists.txt` 读取列表，导致 `pci_pt_mapping.cpp` 及其头文件 `pci_pt_mapping.h` **同时逃逸出内核构建、依赖闭包检查与 freestanding `-O2` 编译校验**。

#### 问题 2：`krnl/hv_host_*` 胶水层与上层状态重度耦合及 `.data` 段膨胀
1. **全局单例穿透与忽略 `void* ctx`**：
   对 `krnl/hv_host_*` 的符号统计显示，本应作为“纯平台回调透传层”的 6 个 `.cpp`（合计 4,681 行）重度依赖全局单例 `g_rt`、`g_host`、`machines`、`bsp_guest`：
   - `krnl/hv_host_mach.cpp`（2,196 行）：直接引用 `g_rt` 21 次、`g_host` 23 次、`machines` 8 次、`bsp_guest` 5 次，另有 12 处匿名/忽略的 `void*` 上下文参数，并通过全局线程态变量 `bsp_guest` + `execution_scope` RAII 隐式切换当前 VM 上下文（`krnl/hv_host_mach.cpp:42-61`）。
   - `krnl/hv_host_pci_vtd.cpp`（882 行）：直接引用 `g_rt` **98 次**、`g_host` 5 次，忽略 `void* ctx` 8 处，并在匿名命名空间内持有全局静态中断状态（`g_pt_pending_irqs`、`g_pt_vec_alloc_mask` 等，`krnl/hv_host_pci_vtd.cpp:18-22`），天然阻塞多 VM 并发直通。
   - `krnl/hv_host_smp.cpp`（573 行）：直接引用 `g_host` **38 次**，忽略 `void* ctx` 14 处。
2. **未纳入 freestanding 门禁**：`hv/tests/arch_closure.sh` 对 6 个 `krnl/hv_host_*.cpp` 的 freestanding `-O2` 编译覆盖率为 **0/6（0%）**，`-MM` 依赖检查仅覆盖 4/6（跳过 `hv_host_mach.cpp` 与 `hv_host_nested.cpp`）。
3. **`.data` 段静态初始化膨胀（实测 88,440 B）**：
   使用与 `arch_closure.sh` 一致的 freestanding `-O2 -DSYLE_KERNEL` 标志编译全部 57 个生产 C++20 TU（41 个 `hvpp/` + 6 个 `krnl/hv_host_*` + 5 个 `krnl/cpu/` + 5 个 `krnl/devices/pci/`），并通过 `size -A`、`nm -S` 与 `objdump -s -j .data` 实测，结果如下：

   | 编译单元（TU） | `.data` 实测大小 | `.bss` 大小 | `.init_array` | 膨胀符号与根因（`objdump` 实证） |
   |---|---:|---:|---:|---|
   | `krnl/hv_host_mach.cpp` | **63,488 B** | 1,909,113 B | 0 B | `detail_rt::g_rt`（63,424 B）内嵌的 `umach`（`vcpus{1}`）、`atomic_tx_state`（`owner_cpu{UINT32_MAX}`）及 `pc_firmware`/`plat_conf`（LAPIC `0xfee00000`、IOAPIC `0xfec00000`、PM `0xb000` 等非零默认成员）迫使整个 62 KiB 结构体从 `.bss` 跌落至 `.data`；另有 `machines[3]{&g_rt}`（24 B）、`bsp_guest=&g_rt`（8 B）、`g_firmware_host_start_err`（8 B） |
   | `krnl/hv_host_smp.cpp` | **24,944 B** | 0 B | 0 B | `detail_rt::g_host`（24,944 B）包含 `HOST_AP_LIMIT`（127）个 `ap_context` 槽位，其中 `krnl::cpu::ap_ref` 成员默认初始化为 `0xffffffff`（`objdump` 实测每 192 B 重复 127 次 `ffffffff`），迫使整个 24.4 KiB 结构体进入 `.data` |
   | `hvpp/hv/vmx/ept.cpp` | **8 B** | 54,913 B | 0 B | 匿名命名空间 `g_next_view_token` 非零初始值（`1`）导致 8 B `.data` |
   | 其余 54 个 freestanding C++20 TU | **0 B** | 18,706,631 B | 0 B | 全部满足 0 B `.data` 与 0 B `.init_array` |
   | **合计（57 个 TU）** | **88,440 B** | **20,670,657 B** | **0 B** | **86.4 KiB 无谓膨胀直接增大磁盘 ELF 镜像体积** |

#### 问题 3：`syle::vm` 与 `vmm`/`machine` 生命周期与所有权倒置
1. **所有权图与依赖图互相矛盾**：
   - `AGENTS.md` 第 1 节定义所有权为 `VMM ──▶ Machine (hvpp/mach/)`，而第 2 节依赖规则却写为 `hvpp/mach/ ──▶ hvpp/vmm ──▶ hvpp/vm/`。
   - 源码实测证实：`hvpp/mach/mach.hpp:9-10` 反向 `#include "../vmm/devmgr.hpp"` 和 `"../vmm/memmgr.hpp"`，`machine::build()` 接受 `memmgr&`, `devmgr&`, `hv&`, `vm&` 四者引用并同时操纵 VMM 资源池与 VM 内部状态；而 `umach`（`hvpp/mach/umach.hpp`）完全不依赖 `machine` 或 `vmm`，仅通过 4 个 C 函数指针桥接回 `krnl/hv_host_mach.cpp`——形成 `mach` 与 `umach` 职责割裂、`mach` 在物理依赖上高于 `vmm` 的倒置格局。
2. **`friend` 穿透与逃逸口破坏封装**：
   - `hvpp/vm/vm.hpp:146-147` 声明 `friend class machine; friend class vmm;`。`syle::vmm` 直接读写 `_vm._state.state`、`_vm._state.handle`、`_vm._irq`、`_vm._clock`（`hvpp/vmm.hpp:46,125,131,136`）。
   - `hvpp/vmm.hpp:61` 注释宣称“no raw mutable vm/hv escape hatch”，但第 109、149、153 行却直接暴露 `vm &guest_vm()`、`bus &bus_devs()`、`hv &arch()` 可变引用逃逸口。
3. **控制状态机与隔离状态分裂**：
   - 理论上 VMM 是外部生命周期与控制状态机的唯一所有者，但实际上 `syle::vm` 仍直接持有 `syle_guest_control _state`、`quarantine_stage` 及 `call()`/`owner_exit()`（`hvpp/vm/vm.hpp:30-32,153-160`），导致 VM 生命周期状态在 `vmm::_phase`、`vm::_state`、`vm::quarantine_stage`、`umach::_configured/_assembled` 及 `krnl` 的 `umach_kernel_runtime` 标志位之间**五处分裂**。

#### 问题 4：`SYLE_WINDOWS_GUEST` 等 Guest OS 宏通过 CMake `INTERFACE` 泄漏至 `hvpp/`
- 虽然当前 `hvpp/` 生产源码内已清理完毕，不含 `SYLE_WINDOWS_GUEST` 等宏的直接引用（源码 grep 为 0 处），但构建链路仍存在严重泄漏：
  - `cmake/uefi_runtime.cmake:127-131` 在 `WINDOWS=ON` 时向 `syle_machine` 的 **`INTERFACE`** 注入了 `SYLE_WINDOWS_GUEST`、`SYLE_NESTED_EXTENDED_PROFILE=1`、`SYLE_WINDOWS_RAM_4G` 与 `SYLE_GUEST_MEMORY_MIB`。
  - `hv/CMakeLists.txt:4` 执行 `target_link_libraries(syle_hv PRIVATE syle_machine)`，导致所有 41 个 `hvpp/` 生产 TU 在 Windows 预设下均被编译器命令行 `-DSYLE_WINDOWS_GUEST` 污染。
  - 同时，公共头文件 `include/syle/host_block.h:13` 与 `include/syle/host_debug.h:11` 直接使用 `#ifdef SYLE_WINDOWS_GUEST` 改变结构体/行为定义；`krnl/devices/virtio_blk/ata_pio.c`（5 处）、`krnl/io/kernel_debugger.c`（3 处）、`krnl/user/ring3.cpp`（2 处）均受此宏控制。任何未来无意在 `hvpp/` 或被其传递包含的公共头文件中引入该宏的修改，都将引发**同一 `hvpp/` 源码在不同预设下的条件编译分叉与静默 ABI 漂移**，且现有 `-MM` 检查完全无法拦截。

#### 问题 5：`hvpp/hv/` 边界瑕疵与 `host/` vs `hvpp/hv/vmx/` 双栈分叉
1. **`hvpp/hv/` 依赖与封装瑕疵**：
   - 虽然 `hvpp/hv/` 当前没有直接 `#include` `vm/`、`vmm/`、`mach/` 或 `krnl/`（向上反向依赖为 0），但 `hvpp/hv/vmx/vmx_probe.cpp:10-12` 直接 `#include <syle/host_log.h>` 与 `<syle/host_memory.h>` 绕过 `host_ops` 依赖契约调用宿主日志函数 `log_text()`（且含 `#ifdef VMX_ROOT_TEST` 测试宏分支）。
   - `hvpp/hv/vmx/vp.hpp:92-93` 包含面向测试的穿透声明 `friend struct nested_test_facade;` 与 `friend struct syle::detail::domain_core_test_access;`。
2. **`host/` 与 `hvpp/hv/vmx/` 双栈分叉**：
   - `host/common/vmx_session.{c,h}`、`host/linux/`、`host/windows/` 维护了一套独立的 C 语言单核 VMXON/VMCS/VMCLEAR/VMXOFF 状态机，与主干 `hvpp/hv/vmx/session.{hpp,cpp}` 完全平行演化，数据结构、错误处理与硬件回收逻辑均未共享，存在维护割裂与概念混淆风险。

#### 问题 6：静态内存池/路由回收、跨核同步、两阶段 I/O、PCI 直通分裂与 Fail-Closed 析构缺口
1. **BAR 路由尾指针回退缺陷（`pt_bar_routes`）**：
   - `hvpp/vm/devices/pt_bar_routes.hpp:46-49` 使用单调递增指针 `_next`（`0xe0000000`–`0xf0000000`，256 MiB）分配 Guest BAR 地址。
   - `hvpp/vm/bus.cpp:553-558` 的 `pt_bar_routes::finish()` 仅在 `rewind_uncommitted && b->last == _next` 且无其他设备越过 `b->start` 时才回退 `_next`。一旦多台直通设备乱序卸载或中途热插拔/回滚，已释放的 BAR 地址窗口无法复用，必须等全部设备清空后调用 `reset_if_empty()`，违背“乱序重试安全且可满容量复用”的静态池不变量。
2. **跨核 `INVEPT` 与 Mailbox 隔离局限**：
   - `krnl/hv_host_smp.cpp:263-302` 的 `krnl_broadcast_invept()` 存在两条不对称通道：非 BSP 核心需通过 `krnl::cpu::ref().request_bsp(eptp, 20000000u)` 走 BSP 单值协作槽，随后对所有 AP 串行逐个调用 `krnl_call_ap_resident()` 同步等待，且仅在 `krnl/cpu/workers.cpp:75` 中限定只有 BSP 可通过 `lookup()` 向 AP 派发任务（非 BSP 发起广播时无法直接调度其他 AP，存在架构上的拓扑不对称与扩展性瓶颈）。
3. **两阶段 I/O 与 PCI 直通映射策略分裂**：
   - `hvpp/vm/devices/dev_ops.hpp:35-48` 同时并存三代回调契约：遗留 `bool pio/mmio/pci_cfg`、事务型 `pio_tx/mmio_tx`、以及两阶段 `pio_stage/pio_commit`，尚未彻底收敛。
   - PCI 直通逻辑横跨四处且存在断链：`hvpp/pci_pt_policy.h`（顶层策略）、`hvpp/vm/devices/pci_pt_mapping.{h,cpp}`（纯映射/MSI-X 挖洞算法，**未编入内核**）、`hvpp/vm/devices/pt_device.{hpp,cpp}` + `pt_bar_routes`（Guest 视图与总线路由）、以及 `krnl/hv_host_pci_vtd.cpp`（882 行内核胶水，内含 32 个裸汇编 `SYLE_PT_IRQ_STUB` 与全局 IRQ 位图）。
4. **Fail-Closed 析构保护缺口**：
   - 审计 `hvpp/` 全部析构函数发现：`vmm`、`hv`、`domain`、`domain::slat`、`ept`、`ept::managed_space`、`entry_state`、`vm`、`vmem`、`object_slot` 已落实“未显式关闭则 `__builtin_trap()`”的 fail-closed 析构。
   - 但以下持有关键生命周期/资源状态的核心类**仍为默认/隐式析构，缺失 fail-closed 断言**：`syle::machine`、`syle::mach::umach`、`syle::memmgr`、`syle::devmgr`、`syle::bus`、`syle::pt_bar_routes`、`syle::vcpu`（`~vcpu() = default`）。

---

### 1.3 实际依赖关系图与现有门禁盲区量化

#### 1. 当前 CMake 目标与宏泄漏依赖图

```mermaid
graph TD
    subgraph CMake_Flags["编译配置与 INTERFACE 目标"]
        FS_CXX["freestanding_cxx<br/>(C++20, -fno-exceptions/-fno-rtti)"]
        FS["freestanding<br/>(-ffreestanding -O1 -Werror)"]
        KFLAGS["syle_kernel_flags<br/>(-DSYLE_KERNEL, -I include/)"]
        MACH["syle_machine (INTERFACE)<br/>⚠️ WINDOWS=ON 时注入:<br/>SYLE_WINDOWS_GUEST<br/>SYLE_NESTED_EXTENDED_PROFILE<br/>SYLE_WINDOWS_RAM_4G"]
    end

    subgraph Build_Targets["构建产物目标"]
        HV["syle_hv (OBJECT)<br/>hv/CMakeLists.txt -> hvpp/CMakeLists.txt<br/>(40 .cpp + 1 .S; 漏编 pci_pt_mapping.cpp)"]
        KRNL["syle_kernel (ELF)<br/>krnl/*.cpp + krnl/devices/pci/*.cpp"]
        MGR["syle_manager (ELF)<br/>user/mgmt/*"]
        LDR["loader (stage0.so -> BOOTX64.EFI)<br/>efi/src/* + boot/*"]
    end

    FS_CXX --> FS --> KFLAGS --> MACH
    MACH -->|"❌ Guest OS 宏泄漏至 hvpp/"| HV
    MACH --> KRNL
    HV --> KRNL
    FS_CXX --> MGR
    KRNL -.->|"POST_BUILD"| CHK["CheckFreestanding.cmake<br/>仅检 nm -u 与 .init_array<br/>(不检 .data)"]
    MGR -.->|"POST_BUILD"| CHK
```

#### 2. 当前真实 `-MM` 传递依赖图（`-DSYLE_KERNEL -DSYLE_NESTED_VMX` 实测）

基于全部 57 个生产 C++20 TU 运行 `g++ -std=c++20 -MM -DSYLE_KERNEL -DSYLE_NESTED_VMX` 提取的模块间真实传递依赖（数字为实测 `(TU, header)` 依赖对数量）：

```mermaid
graph LR
    KH["krnl/hv_host_*<br/>(6 .cpp)"]
    KCPU["krnl/cpu<br/>(5 .cpp)"]
    KPCI["krnl/devices/pci<br/>(5 .cpp)"]
    MACH["hvpp/mach<br/>(2 .cpp)"]
    VMM["hvpp/vmm + hvpp/vmm.*<br/>(4 .cpp)"]
    VM["hvpp/vm<br/>(20 .cpp)"]
    HV["hvpp/hv<br/>(13 .cpp)"]
    SUP["hvpp/support<br/>(2 .cpp)"]
    ROOT["hvpp/(root)<br/>pci_pt_policy.h"]
    IHV["include/hv<br/>(4 .hpp)"]
    ISYLE["include/syle<br/>(20 .h)"]
    IKRNL["include/krnl<br/>(5 .hpp/.h)"]

    KH -->|"16对 (仅mach/nested)"| HV
    KH -->|"12对"| MACH
    KH -->|"19对"| VMM
    KH -->|"150对"| VM
    KH -->|"24对"| SUP
    KH -->|"5对"| KPCI
    KH -->|"24对"| IKRNL
    KH -->|"68对"| ISYLE

    MACH -->|"⚠️ 2对 (与所有权倒置)"| VMM
    MACH -->|"16对"| VM
    MACH -->|"4对"| SUP
    MACH -->|"4对"| IHV
    MACH -->|"2对"| ISYLE

    VMM -->|"30对"| VM
    VMM -->|"1对"| ROOT
    VMM -->|"7对"| SUP
    VMM -->|"14对"| IHV
    VMM -->|"4对"| ISYLE

    VM -->|"11对"| SUP
    VM -->|"14对"| IHV
    VM -->|"8对"| ISYLE

    HV -->|"9对"| SUP
    HV -->|"34对"| IHV
    HV -->|"⚠️ 1对 (vmx_probe->host_log.h)"| ISYLE

    KCPU -->|"18对"| IKRNL
    KCPU -->|"14对"| ISYLE
    KPCI -->|"4对"| IHV
```

#### 3. 现有双门禁覆盖率与盲区量化分析

当前仓库存在两套互相割裂的门禁脚本：**Shell 侧 `hv/tests/arch_closure.sh`**（含 `hv_public_headers.sh`）与 **CMake 侧 `cmake/CheckFreestanding.cmake`**。两者覆盖现状实测对比如下：

| 检查项 | 实际生产资产总量 | `arch_closure.sh` 实测覆盖 | `CheckFreestanding.cmake` 覆盖 | 盲区与缺陷诊断 |
|---|---:|---:|---:|---|
| `hvpp/vm/` 生产 `.cpp` | 20 个 | 19/20（95.0%） | 19/20（95.0%） | **硬编码 `len(vm_tus) != 19`** 且仅解析 `hvpp/CMakeLists.txt`，漏检磁盘上已存在的 `pci_pt_mapping.cpp` |
| `hvpp/vm/` 生产头文件 | 31 个 | 20/31（64.5%） | 不检查 | 手工维护 `VM_FROZEN_C_HEADERS`（4）与 `VM_FROZEN_CXX_HEADERS`（16），**11 个 VM 头文件完全游离**（如 `pt_bar_routes.hpp`、`pci_pt_mapping.h`、`scheduler.hpp`、`bus_binding.hpp`、`cpu_model.hpp`、`mem_region.hpp` 等） |
| `hvpp/` 非 VM 头文件（`hv`/`vmm`/`mach`/`support`/顶层） | 38 个 | **0/38（0%）** | 不检查 | 无任何独立头文件编译与传递依赖检查 |
| `krnl/hv_host_*.cpp` 依赖闭包 | 6 个 | 4/6（66.7%） | 不检查 | 仅检查 4 个非 VMX 文件；`hv_host_mach.cpp` 与 `hv_host_nested.cpp` 无正向依赖白名单约束 |
| `krnl/hv_host_*.cpp` Freestanding `-O2` | 6 个 | **0/6（0%）** | 6/6（仅链接后整镜像） | Shell 门禁未编译任何 `hv_host_*.cpp`，导致 CMake 未构建时无法提前拦截胶水层违规 |
| `.data` 段 0 B 膨胀检查 | 57 个 TU | **0/57（0%）** | **0/57（0%）** | 两套门禁均只检查 `.init_array`/`.fini_array`/`.ctors`/`.dtors`，**完全放行 88,440 B 的 `.data` 静态初始化膨胀** |
| Guest OS 宏隔离 | CMake + 源码 | **0%（未检查）** | **0%（未检查）** | 既未扫描源码/预处理宏，也未拦截 `syle_machine INTERFACE` 向 `syle_hv` 注入 `SYLE_WINDOWS_GUEST` |
| `hvpp/hv/` 反向依赖检查 | 35 个文件 | 仅浅层正则 `grep` | 不检查 | 第 175 行仅用正则匹配 `#include .*(\.\./(vm\|vmm\|mach)/\|krnl/)`，无法拦截通过中间头文件的**传递依赖**，也未对 `hvpp/hv/` 运行 `-MM` 闭包检查 |
| 文档与门禁注释一致性 | `AGENTS.md` / `arch_closure.sh` | 已发生漂移 | — | `AGENTS.md:77` 记载“26 VM TUs + 18 frozen VM headers”，`arch_closure.sh:187` 注释写“18 VM TUs”，实际断言 `19` 且列表含 `20` 个头文件——**人工同步必然漂移** |

---

## 第二章：新版正面架构规范设计

### 2.1 最终四层正交模块契约矩阵（`krnl` → `vmm` → `vm` → `hv`）

根据已拍板的核心架构决策，**取消独立的 `mach`（Machine）层**，最终生产架构收敛为清晰的 **`krnl` → `vmm` → `vm` → `hv` 四层**（辅以底层公共 ABI `include/` 与基础原语 `hvpp/support/`）：
- **`hvpp/mach/mach.{hpp,cpp}` 归并入 `vmm`**：`syle::machine` 本质上是 `VMM` 对 `VM` 的内存/设备/固件装配与逆序拆解逻辑，理应作为 `vmm` 层内部机制，彻底消除此前 `mach` 反向依赖 `vmm/memmgr` 与 `vmm/devmgr` 的角色倒置。
- **`hvpp/mach/umach.{hpp,cpp}` 移除消解**：`umach` 在 `krnl` 与 `vmm` 之间增加了一层冗余的回调桥接与事务状态机（也是此前出现多层状态机脑裂的直接诱因），移除该中间层后，平台配置与宿主桥接直接收口到 `krnl` ↔ `vmm` 边界。

摒弃现有 `arch_closure.sh` 中“枚举 70+ 退役路径黑名单 + 零散正则拒绝”的被动防御模式，建立面向**四层稳态**的**目录级正面模块契约矩阵**。核心原则：
1. **显式白名单优先**：每个目录（模块）只能依赖矩阵中明确允许的下游模块公共头文件；任何未在白名单中的直接或传递 `#include` 一律判定为违规。
2. **公私头文件硬隔离**：跨模块引用**必须且只能**通过该模块声明的 Public Headers（`include/*` 或模块约定的公共入口头）；严禁跨模块 `#include` 内部头（`internal/` 或未导出 `.hpp`）。
3. **单向无环图（DAG）**：模块依赖图严格无环，且**所有权方向与依赖方向完全一致（`krnl` → `vmm` → `vm` → `hv`）**。

| 架构层级 | 生产主干层级 | 目录归属（最终四层稳态） | 单一职责 | 对外公共头（Public Headers） | 内部头（Internal Headers） | 允许依赖白名单（Direct & Transitive） | 严禁依赖（硬红线） |
|---|---|---|---|---|---|---|---|
| **基础层 L0** | 公共 ABI | `include/syle/`、`include/hv/`、`include/krnl/` | 冻结 C11/C++20 跨层契约、配额上限与类型定义 | 目录内全部头文件（按子目录分域） | 无 | 仅 C/C++ freestanding 标准头；`include/hv/` 仅可依赖自身，不得依赖 `include/syle/` 或 `include/krnl/` | 任何 `hvpp/`、`krnl/`、Guest OS 宏 |
| **基础层 L1** | 基础原语 | `hvpp/support/` | 无状态/轻量级 freestanding 并发与事务原语（`aperture_gate`、`object_slot`、`tx_guard`、`diag`、`compact_trace`） | `hvpp/support/*.hpp`、`*.h` | 无 | 仅 freestanding 标准头 + `include/syle/host_log.h`（仅诊断可选） | `hv/`、`vm/`、`vmm/`、`krnl/`、已退场 `hvpp/mach/` |
| **第 1 层（底层）** | **`hv`** | `hvpp/hv/` | 硬件虚拟化执行器（`hv`、`domain`、`slat`、`vp`、`vmx/`、`svm/`、`nested/`） | `include/hv/{hv,domain,vp,hv_types}.hpp`；后端注册仅 `hvpp/hv/vmx/vmx_backend.hpp`（仅限白名单装配点） | `hvpp/hv/**` 其余全部头文件 | `include/hv/`、`hvpp/support/` | `hvpp/vm/`、`hvpp/vmm/`、`krnl/`、`include/syle/*`（通过 `host_ops` 注入日志/内存）、已退场 `hvpp/mach/`、任何 Guest OS 宏 |
| **第 2 层** | **`vm`** | `hvpp/vm/` | 纯 Guest 执行域（`vcpu`、`vmem`、`vclock`、`virq`、`bus`、`scheduler`、纯虚拟设备、直通设备 Guest 视图与虚拟 PC 板级描述符 `plat_conf`） | `hvpp/vm/vm.hpp` 及显式导出的设备/视图头 | `hvpp/vm/**/internal/*` 及非导出头 | `include/hv/`、`include/syle/{guest_control,hv,kernel_limits}.h`、`hvpp/support/` | `hvpp/hv/**`（私有实现）、`hvpp/vmm/`、`krnl/`、已退场 `hvpp/mach/`、全局单例、Guest OS 宏 |
| **第 3 层** | **`vmm`** | `hvpp/vmm/` | **唯一外部生命周期、资源仲裁与 VM 装配编排者**：管理 `CREATE/START/STEP/STOP/DESTROY/REAP` 控制状态机、内部 VM 装配与逆序拆解（吸收原 `machine`）、`memmgr`、`devmgr`、`cpu_pool`、`pci_pt_policy` 及统一 VMM 配置契约 | `hvpp/vmm/vmm.hpp`、`hvpp/vmm/vmm_config.hpp`、`hvpp/vmm/{memmgr,devmgr,cpu_pool}.hpp` | `hvpp/vmm/internal/*`（含内部 `vm_assembler` 与地址布局常量） | `include/hv/`、`include/syle/`、`hvpp/support/`、`hvpp/vm/`（仅公共头） | `hvpp/hv/(vmx\|svm\|backend)/*`、`krnl/`、已退场 `hvpp/mach/`、Guest OS 宏 |
| **第 4 层（宿主）** | **`krnl` 基础服务** | `krnl/cpu/`、`krnl/devices/pci/`、`krnl/mem/`、`krnl/paging/` | 物理 CPU/AP/worker、物理 PCI/VT-d/DMA/MSI-X、物理页分配器与内核页表 | `include/krnl/*.{hpp,h}`、`krnl/devices/pci/*.hpp` | 模块内部实现 | `include/krnl/`、`include/syle/`（`devices/pci/` 允许 `include/hv/hv_types.hpp`） | `hvpp/**`、`krnl/hv_host_*` |
| **第 4 层（宿主）** | **`krnl` 宿主胶水** | `krnl/hv_host/`（收口原 `krnl/hv_host_*`） | 纯上下文透传适配器：**直接对接 `krnl` ↔ `vmm` 边界**，向 `vmm`/`hv` 注入 `vmm_host_ops`/`host_ops`/`vm_host_ops`，承载唯一允许的 `vmx::backend` 接线点（`mach`/`nested`） | `krnl/hv_host/runtime.hpp`（对外仅给 `krnl/boot/`、`krnl/user/`） | `krnl/hv_host/*_internal.hpp` | 全部 L0–L1 与 `hvpp/vmm/`、`hvpp/vm/`、`krnl` 基础服务公共头；仅 `hv_host_mach.cpp`（可重命名为 `hv_host_vmm.cpp`）与 `hv_host_nested.cpp` 额外允许 `hvpp/hv/vmx/vmx_backend.hpp` | 已退场 `hvpp/mach/`；禁止新增全局未封装单例或绕过 `void* ctx` 读写 `g_rt` |

### 2.2 目标态四层架构、`hvpp/mach/` 拆解去向与模块边界

#### 1. 目标态四层架构依赖图（`krnl` → `vmm` → `vm` → `hv`）

```mermaid
graph TD
    subgraph Ring3["Ring 3 管理面"]
        USER["user/mgmt/<br/>管理程序"]
    end

    subgraph L_KRNL["第 4 层：krnl（Ring 0 内核与宿主胶水层）"]
        KBOOT["krnl/boot + krnl/user<br/>启动装配与系统调用分发"]
        KHOST["krnl/hv_host/<br/>纯上下文透传胶水层<br/>直接收口 krnl ↔ vmm 边界<br/>(唯一 vmx_backend 接线点)"]
        KSVC["krnl/cpu + krnl/devices/pci + krnl/mem<br/>物理硬件与内核基础服务"]
    end

    subgraph Core_HVPP["核心 C++20 虚拟化层 (hvpp/) — 100% Guest OS 无关 & 0 B .data"]
        VMM["第 3 层：hvpp/vmm/<br/>唯一生命周期与控制状态机<br/>内置 vm_assembler（原 machine）<br/>memmgr / devmgr / cpu_pool / vmm_config"]
        VM["第 2 层：hvpp/vm/<br/>纯 VM 域模型 (vcpu/vmem/virq/vclock/bus/devices/plat_conf)"]
        HV["第 1 层：hvpp/hv/<br/>底层虚拟化机制 (hv/domain/slat/vmx/svm/nested)"]
        SUP["基础原语：hvpp/support/<br/>Freestanding 并发与事务原语"]
    end

    subgraph Public_ABI["冻结公共契约 (include/)"]
        IHV["include/hv/"]
        ISYLE["include/syle/"]
        IKRNL["include/krnl/"]
    end

    USER -->|"syscall ABI"| KBOOT
    KBOOT --> KHOST
    KHOST -->|"直接配置与宿主桥接 (无 umach)"| VMM
    KHOST --> KSVC
    KHOST -.->|"仅 vmm/nested 后端接线"| HV
    VMM --> VM
    VMM --> IHV
    VM --> IHV
    HV --> IHV
    VMM & VM & HV --> SUP
    KSVC --> IKRNL
    KSVC --> ISYLE
```

#### 2. `hvpp/mach/` 的拆解与迁徙去向（含板级硬件常量归位）

针对当前 `hv_refactor` 中存在的 `hvpp/mach/`（4 个文件）及相关板级硬件常量，按“**归并、消解、归位**”三类彻底拆解：

| 原有资产 / 概念 | 现有位置 | 最终去向 | 具体拆解与收口方式 |
|---|---|---|---|
| `syle::machine` 装配与逆序拆解逻辑 | `hvpp/mach/mach.{hpp,cpp}` | **归并入 `hvpp/vmm/`**（如 `hvpp/vmm/internal/vm_assembler.{hpp,cpp}`） | 保留 Low/High RAM、MMIO 孔洞、固件 ROM 规划、`memmgr`/`devmgr` 授权申请与逆序回滚/拆解逻辑，转为 `syle::vmm` 内部成员组件；由 `vmm` 在 `CREATE`/`DESTROY`/`REAP` 中直接驱动，彻底消除独立 `machine` 层及跨层 `friend class machine;` |
| `syle::mach_cfg` 与 `syle::mach::uconf` / `stor` / `acpi` | `hvpp/mach/mach.hpp`、`hvpp/mach/umach.hpp` | **合并收口至 `krnl` ↔ `vmm` 边界**（`hvpp/vmm/vmm_config.hpp` 或 `include/syle/runtime_profile.h`） | 将两套重叠配置结构统一为单一纯数据配置结构（`syle::vmm_config`，零初始化安全，不含任何 Guest OS 宏），由 `krnl/boot/` 根据 `syle_runtime_profile` 填充后直接传入 `vmm` |
| `syle::mach::umach` 与 `umach::bridge` | `hvpp/mach/umach.{hpp,cpp}` | **彻底消解移除** | 移除冗余的 `_tx`/`_configured`/`_assembled` 事务状态机与 4 函数指针中间桥 `umach::bridge`；`quiesce_all`/`flush_storage`/`release_all` 等宿主资源回调直接通过 `krnl/hv_host/` ↔ `hvpp/vmm/` 的 `vmm_host_ops` 契约对接，`syle::vmm` 成为唯一事务状态机 |
| `syle::mach::install()` 与 `krnl/hv_host_*` 命名空间 | `hvpp/mach/umach.hpp`、`krnl/boot/main.cpp:119`、`krnl/hv_host_*.cpp` | **收口至 `krnl/hv_host/runtime.hpp`** | `krnl/boot/main.cpp` 改为直接调用 `krnl::hv_host::install(boot->runtime)`；逐步将 `krnl/hv_host_*` 中的历史命名空间 `syle::mach::detail_rt` 清理为 `krnl::hv_host`；原 `umach.cpp` 底部的 `#ifndef SYLE_KERNEL` 测试桩迁入 `hvpp/tests/` 并改写为面向 `vmm` 生命周期的单元测试 |
| **板级常量 A：虚拟 PC 硬件寄存器与端口常量** | `hvpp/vm/plat_conf.h`（LAPIC `0xfee00000`、IOAPIC `0xfec00000`、HPET `0xfed00000`、PM1a `0xb000`、i440FX/PIIX3/PIIX4 PCI ID、传统 PIC/PIT/CMOS/UART/KBD 端口） | **保留归位于 `hvpp/vm/plat_conf.h`** | 属于纯 Guest 虚拟 PC 平台与 ACPI 表的设备模型描述符，保留在 `vm` 层；将静态默认成员初始化改写为零初始化静态存储 + 显式 `default_pc_plat_conf()` 工厂函数，消除对 `.data` 段的拖累 |
| **板级常量 B：Guest 地址空间与内存/固件布局装配常量** | `hvpp/mach/mach.{hpp,cpp}`（4 GiB 固件顶界 `0x100000000`、`kPageSize`、`kMaxPtGrants`、EPT 权限/内存类型 `kPermRwx`/`kPermRx`/`kMemTypeWb`、Low/High RAM 与 MMIO 孔洞切分规则） | **归位于 `hvpp/vmm/`**（`hvpp/vmm/internal/board_layout.hpp` 或 `vm_assembler.hpp`） | 属于 VMM 规划 Guest 物理地址空间与映射固件 ROM 的装配不变量，随 `machine` 一并迁入 `hvpp/vmm/` 内部 |
| **板级常量 C：跨层配额上限与物理宿主板级运行档位** | `include/syle/kernel_limits.h`、`include/syle/runtime_profile.h`、`krnl/boot/` | **归位于 `include/syle/`（冻结上限）与 `krnl/boot/`（物理板级参数）** | 跨层编译期上限（如 `SYLE_GUEST_MAX_VCPUS`）冻结在 `include/syle/`；真实宿主机 UEFI/ACPI/RAM/PCI 拓扑与运行档位参数在 `krnl/boot/` 与 `krnl/hv_host/` 装配成纯数据 `vmm_config` 注入 `vmm` |

#### 3. 各核心模块最终边界细则
1. **`krnl/hv_host_*` → `krnl/hv_host/`（第 4 层：纯上下文透传胶水层，直接对接 `vmm`）**：
   - 移除 `umach::bridge` 中间转手层，直接向 `hvpp/vmm/` 提供宿主资源/存储/静默回调（`vmm_host_ops`）并接收启动期 `syle_runtime_profile` 装配 `vmm_config`。
   - 将所有回调的 `void* ctx` 强制绑定到显式 `host_instance*` / `vmm_runtime*`，彻底消除 `krnl/hv_host_pci_vtd.cpp` 的 98 次 `g_rt` 直引、`krnl/hv_host_smp.cpp` 的 38 次 `g_host` 直引，以及 `hv_host_mach.cpp` 的隐式 `bsp_guest` 全局切换。
   - 所有静态大对象（`g_rt`、`g_host`、`machines`、`bsp_guest`）改用零初始化原始存储（`.bss`）+ 显式 `init()` 构造，**强制实现 `.data = 0 B`**。
   - 仅允许 `hv_host_mach.cpp`（后续可重命名为 `hv_host_vmm.cpp`）与 `hv_host_nested.cpp` 引用 `hvpp/hv/vmx/vmx_backend.hpp`，其余文件严禁触碰 `hv/(vmx|svm)/*`。
2. **`hvpp/vmm/`（第 3 层：VMM 编排、内部 VM 装配与唯一生命周期收口）**：
   - 将 `hvpp/vmm.hpp`、`hvpp/vmm.cpp`、`hvpp/vmm_memory.cpp`、`hvpp/pci_pt_policy.h` 全部收口至 `hvpp/vmm/`，同时吸收原 `hvpp/mach/mach.{hpp,cpp}` 为内部 `vm_assembler.{hpp,cpp}`。
   - **收回控制状态机唯一所有权**：将 `syle_guest_control` 状态迁移与 `quarantine_stage` 从 `syle::vm` 上移至 `syle::vmm`（`hvpp/vm/guest_control.cpp` 随之迁入 `hvpp/vmm/`），并彻底消除 `umach` 的重复状态机，使 `vmm` 成为外部可见生命周期的唯一真相源。
   - 关闭 `vmm::guest_vm()` / `arch()` / `bus_devs()` 等无门控可变引用逃逸口，改为受 `_phase` 与 `_transitioning` 门控的窄操作接口，并移除 `hvpp/vm/vm.hpp` 中 `friend class vmm;` 与 `friend class machine;` 对 `vm` 私有成员的穿透访问。
3. **`hvpp/vm/`（第 2 层：纯 VM 域模型与状态封装）**：
   - 剥离管理面控制状态机与上层 `friend`，仅专注 Guest 执行域（`vcpu`、`vmem`、`vclock`、`virq`、`bus`、`scheduler`、纯设备模型与 `plat_conf`）。
   - 收口 PCI 直通映射：明确 `hvpp/vm/devices/pci_pt_mapping.{h,cpp}` 的定位——要么正式纳入 `hvpp/CMakeLists.txt` 作为 `pt_device` 与 `pt_bar_routes` 的唯一纯算法实现，要么与 `pt_device.cpp` 合并去重，消除“磁盘存在但构建遗漏”的孤岛代码。
4. **`hvpp/hv/`（第 1 层：底层虚拟化机制）**：
   - 彻底清理 `hvpp/hv/vmx/vmx_probe.cpp` 对 `<syle/host_log.h>` / `<syle/host_memory.h>` 的直接引用，改为通过 `host_ops` 日志/内存回调注入，使 `hvpp/hv/` 100% 仅依赖 `include/hv/` 与 `hvpp/support/`。
   - 将 `hvpp/hv/vmx/ept.cpp` 中 8 B 的 `g_next_view_token` 改为零初始化（首次分配时 `++token` 或 `fetch_add(1) + 1`），实现 `hvpp/hv/` 0 B `.data`。
   - 清理 `vp.hpp` 中测试专用 `friend` 穿透，改用受控只读诊断查询接口或测试构建隔离适配器。
5. **遗留与外围目录处置边界**：
   - **`hvpp/mach/`**：按上表完成 `mach.{hpp,cpp}` 归并入 `hvpp/vmm/` 与 `umach.{hpp,cpp}` 消解收口后，**彻底删除 `hvpp/mach/` 目录**并由新版门禁永久锁死禁止复生。
   - **`hv/`**：将 `hv/CMakeLists.txt` 合并入 `hvpp/CMakeLists.txt`，12 个契约测试脚本迁入 `hvpp/tests/contracts/`（或 `tests/arch/`），完成过渡后移除 `hv/` 目录。
   - **`host/`**：保持独立外围驱动定位，明确其不与 `hvpp/hv/vmx/` 共享源码，也不进入主干架构门禁；在 `docs/ARCHITECTURE.md` 与 `host/README.md` 标明维护边界。
   - **`host-tests/`**：4 个单测并入 `hvpp/tests/` 后移除顶层 `host-tests/`。
   - **`experiments/` 与 `ms01/`**：先将 `experiments/m4-linux-kvm/domain-guest.S` 迁出至 `guest/domain-probe/`（解耦 `cmake/uefi_runtime.cmake` 对 `experiments/` 的反向引用），再对历史快照与 `ms01/` 执行归档。

---

### 2.3 横切架构不变量

#### 1. 生命周期、所有权与 Fail-Closed 析构语义
- **单一所有权树（严格对齐四层）**：`krnl/hv_host` 拥有 `vmm_runtime` → `vmm` 唯一拥有 `vm_assembler`（原 `machine`）、`hv`、`vm`、`memmgr`、`devmgr`、`cpu_pool` → `vm` 唯一拥有 `vcpu[]`、`vmem`、`bus`、`virq`、`vclock`、`pt_bar_routes` → `domain` 唯一拥有 `slat` 与 `vp[]`。
- **`held` 与 `ready` 分离 + Quarantine 隔离**：资源获取（`held`）与激活（`ready`）严格分离。初始化中途失败按逆序回滚；任何硬件清理步骤失败时保留 `held = true` 并进入 `quarantine`，拒绝复用该槽位直至显式 `reap()` 成功。
- **全量 Fail-Closed 析构**：所有持有活跃资源、借用门控或硬件句柄的类均不得在析构函数中静默吞错或执行可失败的硬件操作。针对现状盘点发现的 7 个缺口类：`umach` 随中间层消解直接移除；`machine` 归并入 `hvpp/vmm/` 为 `vm_assembler` 后补齐显式 `try_teardown()` 与析构 `__builtin_trap()` 断言；其余 5 个类（`memmgr`、`devmgr`、`bus`、`pt_bar_routes`、`vcpu`）同步补齐 `try_close()`/`reset()` 与 fail-closed 析构断言。

#### 2. 锁顺序与跨核同步协议（`INVEPT` / Mailbox / Quarantine）
- **全局锁与门控偏序（自外向内，严禁逆序获取）**：
  1. `vmm` 管理事务锁（`management_guard` / `_transitioning`）
  2. `vm` 成员与运行门控（`_run_gate` → `_aperture_gate`）
  3. `domain` 执行轮次门控（`turn` / `group_turn`）
  4. `hv/vmx` 全局表锁（`g_ept_table_lock` → `g_pcpu_table_lock`；禁止持锁调用跨核 IPI 阻塞等待）
  5. `krnl/cpu/workers` 单核 `mailbox` 状态机（无锁原子 CAS 状态转换）
- **跨核 `INVEPT` 协议收口**：
  - 统一 `broadcast_invept` 的目标核心集合与派发通道：禁止“BSP 走 `request_bsp` 单槽 + AP 走串行阻塞轮询”的不对称设计；引入**并行派发 + 统一屏障回收（scatter-gather）**机制，且在 `quarantine` 期间将超时或未响应的 pCPU 标记为 `detached/failed`，**在全部活跃核心确认完成 `INVEPT` 前严禁释放任何旧 EPT 页帧**。

#### 3. 静态内存池与 BAR/页表分配回收策略
- **禁止仅靠尾指针回退（No Tail-Only Rewind）**：
  - 改造 `pt_bar_routes`（`hvpp/vm/devices/pt_bar_routes.hpp` & `hvpp/vm/bus.cpp`）：用固定容量区间表/位图（例如按页或按对齐块管理的自由区间数组）替代单调 `_next` 指针，支持任意次序的 `withdraw()` → `finish()` 回收与合并，确保乱序回滚或热插拔后 256 MiB BAR 窗口可 100% 满容量复用。
  - 所有静态页池（`memmgr`、`stage2_pages`、L2 VMCS 后备页池）统一遵循“显式状态位（free / active / quarantined）+ 乱序 `reap()`”模式，并配置 ASan/UBSan 故障注入测试覆盖 `fail → quarantine → out-of-order retry → full-capacity re-create` 全链路。

#### 4. 两阶段 I/O 与 Guest OS 策略隔离边界
- **两阶段 I/O 彻底收敛**：
  - 淘汰 `dev_ops` 中的遗留 `bool pio/mmio/pci_cfg` 接口，全面收敛为三态 `io_status`（`ok` / `rejected` / `fault`）：纯软件设备强制使用 `pio_stage`/`pio_commit`（`stage → set_regs → publish`），有外部副作用的设备使用 `pio_tx`/`mmio_tx`，且在 `fault` 时立即锁存 sticky vCPU fault。
- **Guest OS 策略隔离红线**：
  - `hvpp/` 与 `include/hv/` 保持 **100% Guest OS 无关**（既无源码宏，也无编译命令行宏注入）。
  - 所有因 Windows/Linux 差异产生的配置（内存容量、vCPU 数量、ACPI 表模式、早期存储日志、调试器热键）均通过**数据化配置结构（`syle_runtime_profile` / `vmm_config`）**在 `krnl/boot/` 或 `efi/` 层装配，经 `krnl` ↔ `vmm` 边界注入，并仅对具体受影响的 `krnl` C 源文件施加 `PRIVATE` 宏定义，彻底清除 `syle_machine INTERFACE` 上的 Guest OS 宏。

---

### 2.4 分阶段实施与收口路线图（覆盖 `hvpp/mach/` 退场过渡期与四层稳态）

为控制变更半径、确保每步均可独立验证与回滚，建议将落地过程拆分为 **6 个阶段（Phase 0 – Phase 5）**，其中 Phase 0–2 处于 **`hvpp/mach/` 退场过渡期**，Phase 3 完成 **`krnl` → `vmm` → `vm` → `hv` 四层稳态收敛**：

| 阶段 | 架构演进状态 | 目标范围 | 前置依赖 | 建议小 PR 拆分粒度 | 量化验收标准 |
|---|---|---|---|---|---|
| **Phase 0** | 退场过渡期（冻结） | **同源清单与新版门禁基线落地** | 本方案评审通过 | PR 0.1：新增 `arch/manifest.json`（将 `hvpp_mach` 标为 `deprecating` 退场冻结模块）与只读/豁免模式新版门禁脚本 | 新门禁可精确输出全部债项并锁死 `hvpp/mach/` 只出不进（禁止新增文件与新增外部引用）；旧 `arch_closure.sh` 保持 PASS |
| **Phase 1** | 退场过渡期 | **清零 `.data` 膨胀 & 修复构建清单遗漏** | Phase 0 | PR 1.1：`krnl/hv_host_mach.cpp`、`hv_host_smp.cpp`、`ept.cpp` 及 `plat_conf` 默认初始化迁回 `.bss`（0 B `.data`）<br/>PR 1.2：收口 `pci_pt_mapping.cpp` 与 `hvpp/CMakeLists.txt` | 全部 57+ 个 freestanding C++20 TU 实测 **`.data == 0 B`**；`hvpp/` 生产文件 100% 纳入构建，移除门禁中 `.data` 豁免项 |
| **Phase 2** | 退场过渡期 | **切断 Guest OS 宏泄漏 & 净化 `hvpp/hv/`** | Phase 0 | PR 2.1：从 `cmake/uefi_runtime.cmake` 的 `syle_machine INTERFACE` 移除 `SYLE_WINDOWS_GUEST` 等宏，收窄为 `krnl` 局部 `PRIVATE` 定义或数据配置<br/>PR 2.2：`vmx_probe.cpp` 改经 `host_ops` 注入日志，移除 `<syle/host_log.h>` 直连 | `syle_hv` 在全部 CMake Presets 下编译参数 0 个 Guest OS 宏；`hvpp/hv/` 仅依赖 `include/hv/` + `hvpp/support/` |
| **Phase 3** | **切换至四层稳态** | **取消 `hvpp/mach/`、目录收口与四层所有权扶正** | Phase 1, 2 | PR 3.1：`hvpp/vmm.*` 与 `pci_pt_policy.h` 迁入 `hvpp/vmm/`；将 `hvpp/mach/mach.{hpp,cpp}` 归并入 `hvpp/vmm/`（`vm_assembler.{hpp,cpp}`），地址布局常量随之归位<br/>PR 3.2：消解 `hvpp/mach/umach.{hpp,cpp}`，配置与宿主桥接直接收口至 `krnl/hv_host/` ↔ `hvpp/vmm/`（同步迁移 `krnl/boot/main.cpp` 与相关单测），**删除 `hvpp/mach/` 目录**<br/>PR 3.3：`guest_control` 与 `quarantine_stage` 上移至 `vmm`，移除 `vm` 中 `friend class vmm/machine` 与 `vmm` 逃逸口；合并 `hv/CMakeLists.txt` 入 `hvpp/`，迁移 `hv/tests/` 后移除 `hv/` 目录 | 磁盘与 CMake 中 **0 个 `hvpp/mach/` 与 `hv/` 文件**；依赖图 100% 收敛为 `krnl` → `vmm` → `vm` → `hv`；`arch/manifest.json` 切换至四层稳态（`hvpp/mach/**` 写入 `forbidden_legacy_paths`）；4 个运行时 Presets 与 `host-tests` 全通 |
| **Phase 4** | 四层稳态加固 | **`krnl/hv_host` 去单例化 & 横切不变量补齐** | Phase 3 | PR 4.1：`hv_host_*` 全面上下文透传（消除 `g_rt`/`g_host`/`bsp_guest` 与历史 `syle::mach::detail_rt` 命名）<br/>PR 4.2：`pt_bar_routes` 区间池改造 + 6 个留存缺口类（`vm_assembler`/`memmgr`/`devmgr`/`bus`/`pt_bar_routes`/`vcpu`）fail-closed 析构补齐 + 遗留 `bool` I/O 淘汰<br/>PR 4.3：跨核 `INVEPT` 并行派发与故障注入测试 | `krnl/hv_host` 无跨 VM 全局可变状态；ASan/UBSan 故障注入测试通过乱序回收与满容量重建；0 个未保护析构 |
| **Phase 5** | 四层稳态完结 | **外围目录归档 & 门禁全面切严** | Phase 4 | PR 5.1：`domain-guest.S` 迁出 `experiments/`，`host-tests/` 合并，归档 `ms01/` 与历史快照<br/>PR 5.2：清空门禁临时豁免表，彻底下线旧 `arch_closure.sh` | 新版目录驱动门禁在四层稳态下 **0 豁免项全绿通过**；`docs/` 与 `arch/manifest.json` 自动化一致性校验 100% 通过 |

---

## 第三章：新版目录驱动自动化门禁设计

为彻底解决现有 `hv/tests/arch_closure.sh` 硬编码清单、浅层正则、覆盖率不足、不检 `.data` 与不检 CMake 宏泄漏的问题，新版门禁采用**“单一真相源（Single Source of Truth）+ 目录自动发现 + 编译器驱动校验”**架构。

### 3.1 同源模型（Single Source of Truth）

在仓库新增唯一架构边界声明文件 **`arch/manifest.json`**（替代分散在 `AGENTS.md`、`hvpp/CMakeLists.txt`、`arch_closure.sh` 中的多份手工列表），由一个统一校验引擎 **`tools/arch_gate.py`**（Python 3，零外部第三方依赖）与 CMake 协同消费：

```mermaid
flowchart LR
    MF["arch/manifest.json<br/>(唯一真相源:<br/>模块目录、公私头边界、<br/>依赖白名单、构建目标映射、<br/>宏隔离与 .data 约束)"]

    MF -->|"1. CMake 配置期校验"| CM["cmake/ArchGate.cmake<br/>• 校验 target_sources 与磁盘 100% 匹配<br/>• 校验 syle_hv 无 Guest OS 宏<br/>• 导出 compile_commands / 目标元数据"]
    MF -->|"2. 独立门禁脚本"| PY["tools/arch_gate.py<br/>• 目录自动发现与漏编报错<br/>• -MM 正面传递依赖闭包校验<br/>• Freestanding -O2 + 0 B .data 校验<br/>• 源码/预处理双层宏扫描"]
    MF -->|"3. 文档一致性检查"| DOC["docs/ARCHITECTURE.md<br/>• 自动校验文档中声明的模块表/边界<br/>  与 manifest 同步不漂移"]

    CM --> CI["本地开发 / CTest / CI 统一门禁"]
    PY --> CI
    DOC --> CI
```

#### `arch/manifest.json` 核心结构示例（最终四层稳态）

```json
{
  "schema_version": 1,
  "architecture_mode": "four_layer_steady_state",
  "global_invariants": {
    "forbidden_legacy_paths": [
      "hvpp/mach/**",
      "hv/**"
    ],
    "forbidden_guest_os_macros": [
      "SYLE_WINDOWS_GUEST",
      "SYLE_LINUX_GUEST",
      "SYLE_M2_WINDOWS",
      "SYLE_M2_LINUX",
      "SYLE_WINDOWS_RAM_4G",
      "SYLE_NESTED_EXTENDED_PROFILE"
    ],
    "freestanding_cxx_flags": [
      "-std=c++20", "-ffreestanding", "-fno-exceptions", "-fno-rtti",
      "-fno-threadsafe-statics", "-fno-use-cxa-atexit",
      "-mno-red-zone", "-mgeneral-regs-only", "-fno-pic", "-fno-pie",
      "-Wall", "-Wextra", "-Werror", "-O2"
    ],
    "max_data_bytes": 0,
    "forbidden_sections": [".preinit_array", ".init_array", ".fini_array", ".ctors", ".dtors"],
    "forbidden_undef_symbols_regex": "^(__cxa_|_Unwind_|__gxx_|_Znwm|_ZdlP)"
  },
  "modules": {
    "include_hv": {
      "roots": ["include/hv"],
      "public_headers": ["include/hv/*.hpp"],
      "allowed_deps": ["include_hv"],
      "guest_os_macro_free": true
    },
    "hvpp_support": {
      "roots": ["hvpp/support"],
      "cmake_target": "syle_hv",
      "public_headers": ["hvpp/support/*.hpp", "hvpp/support/*.h"],
      "allowed_deps": ["hvpp_support"],
      "freestanding_o2": true,
      "max_data_bytes": 0,
      "guest_os_macro_free": true
    },
    "hvpp_hv": {
      "roots": ["hvpp/hv"],
      "cmake_target": "syle_hv",
      "public_headers": ["include/hv/*.hpp"],
      "restricted_headers": {
        "hvpp/hv/vmx/vmx_backend.hpp": ["krnl/hv_host/hv_host_vmm.cpp", "krnl/hv_host/hv_host_nested.cpp"]
      },
      "allowed_deps": ["include_hv", "hvpp_support", "hvpp_hv"],
      "freestanding_o2": true,
      "max_data_bytes": 0,
      "guest_os_macro_free": true
    },
    "hvpp_vm": {
      "roots": ["hvpp/vm"],
      "cmake_target": "syle_hv",
      "public_headers": ["hvpp/vm/*.hpp", "hvpp/vm/**/*.h", "hvpp/vm/**/*.hpp"],
      "allowed_deps": ["include_hv", "include_syle", "hvpp_support", "hvpp_vm"],
      "freestanding_o2": true,
      "max_data_bytes": 0,
      "guest_os_macro_free": true
    },
    "hvpp_vmm": {
      "roots": ["hvpp/vmm"],
      "cmake_target": "syle_hv",
      "public_headers": ["hvpp/vmm/*.hpp"],
      "internal_headers": ["hvpp/vmm/internal/*.hpp"],
      "allowed_deps": ["include_hv", "include_syle", "hvpp_support", "hvpp_vm", "hvpp_vmm"],
      "freestanding_o2": true,
      "max_data_bytes": 0,
      "guest_os_macro_free": true
    },
    "krnl_hv_host": {
      "roots": ["krnl/hv_host"],
      "cmake_target": "syle_kernel",
      "allowed_deps": [
        "include_hv", "include_syle", "include_krnl",
        "hvpp_support", "hvpp_vm", "hvpp_vmm",
        "krnl_cpu", "krnl_pci", "krnl_core", "krnl_hv_host"
      ],
      "freestanding_o2": true,
      "max_data_bytes": 0,
      "extra_defs": ["-DSYLE_KERNEL"]
    }
  },
  "temporary_waivers": []
}
```

#### 双阶段演进规则：退场过渡期（Phase 0–2）→ 四层稳态（Phase 3+）

为避免重构中途“一刀切导致 CI 不可用”或“过渡期新增对 `hvpp/mach/` 的反弹依赖”，门禁通过 `arch/manifest.json` 显式区分两个受控阶段：

| 门禁维度 | 退场过渡期规则（Phase 0 – Phase 2） | 最终四层稳态规则（Phase 3 完成后） |
|---|---|---|
| **`hvpp/mach/` 目录与文件** | 登记为 `deprecating` 冻结模块，**只出不进**：文件清单锁死为现有 4 个文件（`mach.{hpp,cpp}`、`umach.{hpp,cpp}`），禁止新增任何文件或增大 `.data` | 从 `modules` 移除并写入 `forbidden_legacy_paths: ["hvpp/mach/**"]`；磁盘若存在 `hvpp/mach/` 或任何引用即 **FAIL** |
| **对 `hvpp/mach/` 的外部依赖** | 仅白名单放行存量调用点（`krnl/hv_host_*`、`krnl/boot/main.cpp` 及既有测试）；**严禁 `hvpp/vmm/`、`hvpp/vm/`、`hvpp/hv/` 新增任何对 `hvpp/mach/` 的 `#include`** | 全仓库生产源码与 CMake 中 **0 处允许引用 `hvpp/mach/`**，彻底消除反向或冗余中间层 |
| **`krnl` ↔ `vmm` 边界与 `vmx_backend.hpp`** | 过渡期允许 `krnl/hv_host_mach.cpp` 与 `krnl/hv_host_nested.cpp` 按现有路径接线；`.data` 豁免项记录 `limit_bytes` 只降不升 | 严格锁死 `krnl` → `vmm` → `vm` → `hv` 四层正面依赖白名单；`hvpp/vmm/internal/*` 禁止 `krnl` 直接包含；`temporary_waivers` 清零 |

### 3.2 100% 生产级 C++20 TU 与头文件全覆盖机制

1. **目录自动发现（消除硬编码数量）**：
   - `tools/arch_gate.py` 递归遍历 `arch/manifest.json` 中每个模块的 `roots`（自动排除显式声明的 `tests/` 子目录），枚举全部 `.cpp`、`.c`、`.S`、`.hpp`、`.h` 文件。
   - **未归属文件报错**：若 `hvpp/` 或 `krnl/hv_host*` 下出现不属于任何已注册模块的新文件，门禁立即失败，强制开发者显式归类。
2. **CMake 清单与磁盘双向差集校验（漏编即报错）**：
   - 在 `cmake/ArchGate.cmake` 中，于 `syle_hv`、`syle_kernel` 定义完成后自动提取 `get_target_property(_srcs <target> SOURCES)` 并写出 `${CMAKE_BINARY_DIR}/arch_targets.json`（或在无构建目录时由 `arch_gate.py` 解析 CMake 清单作为快速离线检查）。
   - 计算对称差集：
     - `磁盘生产源码 - CMake SOURCES ≠ ∅` → **FAIL（漏编生产源码，如当前 `pci_pt_mapping.cpp` 会立即被拦截）**；
     - `CMake SOURCES - 磁盘生产源码 ≠ ∅` → **FAIL（清单含幽灵文件）**。
3. **100% 头文件自包含编译检查**：
   - 对模块内**每一个** `.hpp`（C++20）与 `.h`（C11/C++20 双模式）自动生成仅含单行 `#include "<header>"` 的临时包装 TU，执行 `-fsyntax-only` 与 `-MM` 校验，确保 **69/69 个 `hvpp/` 生产头文件与 29/29 个 `include/` 公共头文件**全部自包含且无隐式前置包含依赖。

### 3.3 基于正面依赖矩阵的传递依赖闭包检查（`-MM`）

对自动发现的每一个生产 TU 与每一个生产头文件，在多组配置宏组合下（如 `-DSYLE_KERNEL`、`-DSYLE_KERNEL -DSYLE_NESTED_VMX`）执行 `g++ -MM` / `gcc -MM`：
1. **路径规范化与防逃逸**：沿用并强化 `run_mm_deps` 的真实路径规范化逻辑，拒绝任何逃逸出仓库根目录或包含 Make 特殊字符的路径。
2. **正面模块白名单判定**：将 `-MM` 输出的每一条依赖头文件映射回其所属模块 `M_dep`：
   - 规则 A（模块级白名单）：`M_dep ∈ allowed_deps[M_src]`，否则报错并打印精确依赖路径；
   - 规则 B（公私头边界）：当 `M_dep != M_src` 时，该头文件必须匹配 `M_dep.public_headers`，或者命中 `M_dep.restricted_headers` 中针对当前 `TU` 的显式授权（例如 `hvpp/hv/vmx/vmx_backend.hpp` 仅授权给 `krnl/hv_host/hv_host_vmm.cpp`（过渡期为 `krnl/hv_host_mach.cpp`）与 `krnl/hv_host/hv_host_nested.cpp`）；
   - 规则 C（传递污染溯源）：一旦命中违规依赖，自动追加 `-H`（头文件包含树）输出完整 `#include` 链（例如 `A.cpp -> B.hpp -> C.hpp -> forbidden.hpp`），极大降低排障成本。

### 3.4 Freestanding `-O2` 编译 + 0 B `.data` 段膨胀校验

将 freestanding 检查从“仅覆 40 个 `hvpp/` TU 且不检 `.data`”升级为**覆盖全部内核态 C++20 模块（`hvpp/**` + `krnl/hv_host_*` + `krnl/cpu/*` + `krnl/devices/pci/*`）的全量编译 + ELF 段与符号审计**：

1. **全量独立编译**：对所有标记 `freestanding_o2: true` 的 TU 使用 `global_invariants.freestanding_cxx_flags`（加模块 `extra_defs`）编译生成 `.o` 目标文件。
2. **四项二进制硬校验**：
   - **禁止静态构造/析构段**：`readelf -SW <obj>` 严禁出现 `.preinit_array`、`.init_array`、`.fini_array`、`.ctors`、`.dtors`；
   - **禁止 C++ 运行时符号**：`nm -u <obj>` 严禁匹配 `__cxa_*`、`_Unwind_*`、`__gxx_*`、`_Znwm`、`_ZdlP`；
   - **0 B `.data` 段门禁**：解析 `readelf -SW <obj>`（或 `size -A <obj>`），汇总所有 `.data` 及 `.data.*` 段字节数，断言 `data_bytes <= max_data_bytes`（默认 **0 B**）；若超限，自动调用 `nm -S --size-sort <obj>` 列出全部 `D`/`d` 符号及大小直接报错；
   - **限时显式豁免机制**：仅在过渡期（Phase 0–1）允许在 `arch/manifest.json` 的 `temporary_waivers` 中为具体文件声明**不可增长的上限**（如 `limit_bytes: 63488`，只许降不许升；且一旦实际值降至 `0 B`，门禁反而提示删除过期豁免项，防止豁免永久残留）。
3. **链接后整镜像复核**：保留并增强 `cmake/CheckFreestanding.cmake`，在整镜像 `syle_kernel`、`syle_manager` 链接后同时复核未定义符号、构造段与整镜像 `.data` 预算上限。

### 3.5 Guest OS 宏双重隔离校验

为防止“源码干净但 CMake 命令行悄悄注入”的漏洞重演，建立**编译参数层 + 源码/预处理层**双重拦截：

1. **第一重：CMake 目标编译参数审计（拦截 `INTERFACE` 泄漏）**：
   - 在 `cmake/ArchGate.cmake` 中，对 `arch/manifest.json` 里所有标记 `guest_os_macro_free: true` 的 CMake 目标（如 `syle_hv`），在配置/生成期使用生成器表达式检查 `$<TARGET_PROPERTY:syle_hv,COMPILE_DEFINITIONS>` 及每个源文件的 `COMPILE_DEFINITIONS`，或在构建期解析 `compile_commands.json`：
   - 凡出现 `-D(SYLE_WINDOWS_GUEST|SYLE_LINUX_GUEST|SYLE_M2_WINDOWS|SYLE_M2_LINUX|SYLE_WINDOWS_RAM_4G|SYLE_NESTED_EXTENDED_PROFILE)` 一律在 **CMake 配置阶段即 `FATAL_ERROR`**（尤其在 `windows-4vcpu-nested` 预设下必测）。
2. **第二重：源码词法与预处理扫描（拦截隐式头文件泄漏）**：
   - 词法扫描：对所有 `guest_os_macro_free: true` 模块的全部源码与头文件执行词法级检查（跳过注释），禁止出现任何禁用 Guest OS 宏标识符；
   - 预处理校验：对模块内关键入口头执行 `g++ -dM -E` 导出最终宏表，确保即使在引入 `include/syle/*` 后，也不存在任何间接定义或依赖 Guest OS 宏的条件分支。

### 3.6 门禁执行流与 CI/本地集成方案

1. **统一入口与向后兼容**：
   - 新增 `tools/arch_gate.py` 作为核心执行引擎，支持子命令：`--check-inventory`（盘点与 CMake 差集）、`--check-deps`（`-MM` 正面闭包）、`--check-freestanding`（`-O2` + 0 B `.data`）、`--check-macros`（双层宏隔离）、`--all`（默认全量，支持多线程并行编译，预计全量耗时 < 10 秒）。
   - 过渡期内 `hv/tests/arch_closure.sh` 保留为薄包装脚本调用 `python3 tools/arch_gate.py --all`，确保现有 `krnl/tests/linux_host_contracts.sh`、`ctest --preset host-tests` 与开发习惯无缝兼容。
2. **CTest 与 Presets 联动**：
   - `host-tests` 预设默认注册 `arch_gate` 为首项测试（无需 GNU-EFI 即可运行）；
   - `windows-4vcpu-nested`、`linux-default`、`linux-nested`、`runtime-smp-nested` 在 CMake 配置期自动触发 `ArchGate.cmake` 校验，确保所有 4 个运行时预设均受 CMake 目标级宏隔离与清单差集约束。

---

## 附录：关键盘点命令与实测数据汇总

以下所有命令均已在当前 `hv_refactor`（`13e2848`）工作树实测通过，团队评审时可直接复现核验。

### A. 关键复现命令

```sh
# 1. 验证现有架构门禁基线
sh hv/tests/arch_closure.sh

# 2. 核对 hvpp/ 磁盘生产源码与 hvpp/CMakeLists.txt 差集（复现 pci_pt_mapping.cpp 遗漏）
python3 -c '
import os, re
cmake = set(re.findall(r"\$\{CMAKE_CURRENT_SOURCE_DIR\}/(\S+)", open("hvpp/CMakeLists.txt").read()))
disk = set()
for dp, _, fns in os.walk("hvpp"):
    if dp.startswith("hvpp/tests"): continue
    for f in fns:
        if f.endswith((".cpp", ".S")):
            disk.add(os.path.relpath(os.path.join(dp, f), "hvpp"))
print("磁盘有但 CMake 漏编:", sorted(disk - cmake))
print("CMake 有但磁盘缺失:", sorted(cmake - disk))
'

# 3. 实测全部 57 个 freestanding C++20 TU 的 .data 段大小（复现 88,440 B 膨胀）
python3 -c '
import os, subprocess, tempfile
flags = ["-std=c++20","-ffreestanding","-fno-exceptions","-fno-rtti",
         "-fno-threadsafe-statics","-fno-use-cxa-atexit",
         "-mno-red-zone","-mgeneral-regs-only","-fno-pic","-fno-pie","-O2","-DSYLE_KERNEL",
         "-Iinclude","-Ihv","-Ihvpp","-Ikrnl"]
tus = []
for dp, _, fns in os.walk("hvpp"):
    if dp.startswith("hvpp/tests"): continue
    tus += [os.path.join(dp, f) for f in sorted(fns) if f.endswith(".cpp")]
tus += [f"krnl/{f}" for f in sorted(os.listdir("krnl")) if f.startswith("hv_host_") and f.endswith(".cpp")]
for sub in ("krnl/cpu", "krnl/devices/pci"):
    tus += [f"{sub}/{f}" for f in sorted(os.listdir(sub)) if f.endswith(".cpp")]
with tempfile.TemporaryDirectory() as d:
    total = 0
    for i, tu in enumerate(tus):
        o = f"{d}/{i}.o"
        subprocess.check_call(["g++", *flags, "-c", tu, "-o", o])
        out = subprocess.check_output(["size", "-A", o], text=True)
        dsz = sum(int(p[1]) for l in out.splitlines() if len(p:=l.split())>=2 and p[1].isdigit() and (p[0]==".data" or p[0].startswith(".data.")))
        total += dsz
        if dsz: print(f"{tu}: .data={dsz} B")
    print(f"Total TUs={len(tus)}, Total .data={total} B")
'
```

### B. 实测数据总览表

| 统计项 | 实测结果 | 备注 |
|---|---|---|
| 现有门禁基线 `sh hv/tests/arch_closure.sh` | `PASS` | `hv_public_headers`（4 C++20 + 2 C11）+ `arch_closure`（19 VM TUs + 20 frozen VM headers） |
| `hvpp/` 生产 `.cpp` / `.S` / 头文件数 | 41 / 1 / 69 | `hvpp/vm/` 含 20 `.cpp` + 31 头文件；`pci_pt_mapping.cpp` 未入 `hvpp/CMakeLists.txt` |
| `hvpp/vm/` 未被 `arch_closure.sh` 覆盖的头文件 | 11 个 | `bus_binding.hpp`、`pci_pt_mapping.h`、`pt_bar_routes.hpp`、`uart/runtime.h`、`virtio_blk/backend.h`、`guest_control.h`、`plat_conf.h`、`scheduler.hpp`、`vcpu/cpu_model.hpp`、`vcpu/policy.h`、`vmem/mem_region.hpp` |
| 57 个 freestanding C++20 TU 实测段汇总 | `.text` 341,034 B / `.data` **88,440 B** / `.bss` 20,670,657 B | `.init_array` = 0 B；非零 `.data` 集中在 3 个 TU（`hv_host_mach.cpp` 63,488 B、`hv_host_smp.cpp` 24,944 B、`ept.cpp` 8 B） |
| `krnl/hv_host_*` 全局单例直接引用次数 | `g_rt`: 120 / `g_host`: 67 / `machines`: 11 / `bsp_guest`: 5 | 仅 `hv_host_pci_vtd.cpp` 一文件引用 `g_rt` 98 次 |
| `hvpp/` 生产代码 `friend` 声明总数 | 28 处 | 含 `vm.hpp` 跨层 `friend class machine/vmm` 及 `vp.hpp` 测试 `friend` 穿透 |
| `hvpp/` 缺失 fail-closed 析构的核心类 | 7 个 | `machine`、`umach`、`memmgr`、`devmgr`、`bus`、`pt_bar_routes`、`vcpu` |
