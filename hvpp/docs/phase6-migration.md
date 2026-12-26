# Phase 6 M23 普通 vCPU 跨核迁移

基线 `bb7b3e8a`，改动前核对归属如下。本阶段没有移动或退役文件。

|文件|既有归属与改动边界|
|---|---|
|`hvpp/vm/vm.{hpp,cpp}`|VM 持有轮次和成员门，提供轮间单 vCPU 操作。调度策略留给调用方。|
|`include/hv/vp.hpp`, `hvpp/hv/backend/hv_backend.hpp`|公共 VP 接口、转换互斥、绑定及固定核记录。|
|`hvpp/hv/vmx/vmx_backend.hpp`, `hvpp/hv/vmx/vp.{hpp,cpp}`|VMCS、原生帧引用、状态及页分配来源归 VP。执行核与分配核分开记录。|
|`hvpp/hv/vmx/session.{hpp,cpp}`|每个物理核持有 VMXON、宿主状态、当前 VMCS、传输及引用计数。|
|`krnl/hv_host_mach.cpp`, `krnl/hv_host_smp.cpp`|内核提供每 vCPU 的原生帧、实际核编号、AP 调用及超时退休证明。本改动沿用这些服务。|
|`hvpp/tests/migration.cpp`, `hv/tests/migration.sh`|专用宿主传输模型和故障注入。|

## 调度接口

BSP 在所有相关工作已返回并退出 `parallel_round` 后，调用 `vm::migrate_cpu(id, target_pcpu)`。调用方必须串行化生命周期、调度和物理核的 VMX 操作。该接口只移动一个 vCPU，批次中的失败不撤销此前已经完成的迁移。调用方应在整批成功后再发布新的运行计划。首次绑定仍由正常执行路径完成。

- VM 获取运行门、拓扑保护和独占轮次，要求成员静止且没有待完成的 PIO。未绑定返回 `not_bound`。已绑定到同一目标时无需移动。VP 的转换保护覆盖整个迁移。普通的 `bind_pcpu` 和 `unbind_pcpu` 仍受固定核约束。
- 已配置 Nested、持有逻辑 VMCS12、活跃 L2 或遗留 VMCS02 状态的 vCPU 保持原核。迁移预检要求目标 VMX 会话可用，XSTATE 支持覆盖来宾需求，VMX_BASIC、控制能力、物理地址宽度、定时器比例、固定 CR 位和 EPT/VPID 能力相同。引导器借用的 VMCS 不进入该路径。
- 先预留目标核会话。来源核确认当前 VMCS、EPTP 和 VPID 开关，在本核执行 `VMCLEAR`，清零原生帧的 `resume`，然后执行 `INVEPT`。启用 VPID 时读取实际非零标识并执行 `INVVPID`。两类失效优先采用单上下文，缺少单上下文能力时使用全上下文。VPID 关闭时沿用硬件在进入和退出时对无标识翻译的处理。
- 来源清退成功后转移执行引用，保持原 EPT 关联和页分配记录。目标实际核先执行同样的失效，随后 `VMPTRLD` 并核实当前页，重写本核宿主返回字段。硬件保存的同一 VMCS 承载完整来宾状态及控制字段，迁移绕过初始绑定的 `sync_full_vmcs`。通用寄存器、CR2、扩展状态、MSR、虚拟 APIC 和待注入事件仍归原 VP。汇编入口在下次运行时写入当前宿主 RSP/RIP，以 `VMLAUNCH` 重新进入。迁移本身不运行来宾。

## 失败和销毁

来源 AP 派发前 `busy` 可以在下一次轮间重试。硬件操作失败、超时未确认或来源清退后目标未就绪均禁止该 VP 再次执行。此时 `bound_pcpu()` 仅标识清理责任核。调用方须停止该批次，并按既有 VM、domain 顺序销毁。

跨核请求只引用常驻 VP。未取得相应令牌的退休证明前，销毁不得重用请求或归还页。退休后在责任核重试未完成的清退或失效，已确认的 `VMCLEAR` 不重放。目标选择部分失败视作可能已激活，在目标核清退。页归还失败保留原分配者及占用记录，允许其他 VP 先销毁并单独重试本 VP。

## 验证范围

- 结构验证包括 `git diff --check`、`sh hv/tests/arch_closure.sh`，以及改动相关 HV/VM 编译单元的 `-DSYLE_KERNEL`、`-O1` 和 `-O2` 可重定位链接检查。
- `sh hv/tests/migration.sh` 以 ASan/UBSan 跑真实 domain、VM、VP 和 VMX 后端，宿主传输模拟两个核、按物理页区分的 VMCS 和延迟工作。覆盖往返、同核多 VP 选择、非目标核拒绝、单上下文与全上下文失效、禁用 VPID、PIO 与 Nested 拒绝、读写和清退故障、失效故障、来源和目标超时、销毁重试与乱序释放后满容量重建。普通回归另见 `sh hv/tests/hv_core_design.sh` 与 `sh hv/tests/vm_io_contracts.sh`。
- 专项传输模型没有执行真实 VMX 指令。物理 VT-x、Nested L2、VT-d、PCI 及 AMD SVM 不在此证据范围。
