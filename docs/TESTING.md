# 验证指南

[构建命令](README.md) · [来宾运行](m2/README.md) · [系统架构](ARCHITECTURE.md)

## 按改动选择检查

从仓库根目录执行。宿主测试可独立运行，EFI 镜像测试需要 GNU-EFI、QEMU 和配套 OVMF。硬件验证单独记录平台、镜像和日志。

| 变更 | 检查入口 | 重点 |
|---|---|---|
| 依赖与编译 | `sh hv/tests/arch_closure.sh` | 包含方向、公开头、freestanding 编译和运行库符号 |
| 内存与页表 | `sh krnl/tests/memory.sh`、`sh krnl/tests/memory_model.sh`、`sh krnl/tests/paging_alias.sh` | 所有权、分配失败恢复、可写别名和 TLB 失效 |
| 来宾 I/O | `sh hv/tests/vm_io_contracts.sh` | 寄存器提交、设备发布、拒绝与不可恢复故障 |
| PCI 与 DMA | `sh krnl/tests/pci_pt.sh` | BAR、MSI-X、回滚、隔离后重试和容量恢复 |
| 只读 VirtIO 实验 | `sh tests/virtio_ro/bounded_span.sh` | 仅验证跨度计算。静态链接检查另用 `sh tests/virtio_ro/final_link.sh NEW_OUTPUT_DIRECTORY` |
| Ring 3 管理 | `sh user/mgmt/tests/firmware_lifecycle.sh` | 句柄、暂停、重建、回收与失败重试 |

资源生命周期变更需覆盖部分初始化失败、回滚失败、隔离、乱序重试和满容量重建。宿主模型通过不能代替物理 VT-x、VT-d、MSI-X 或真实 DMA 验证。

## EFI 启动与权限

```sh
bash efi/tests/smoke.sh
bash efi/tests/ring3.sh
```

核对 QEMU 退出码 33 和按序出现的日志标记。Ring 3 用例 0 要求四次系统调用后正常退出。用例 1 至 4 分别要求读内核页、写代码页、从栈执行、端口访问触发 `#PF(5)`、`#PF(7)`、`#PF(21)` 和 `#GP(0)`。这组诊断使用平坦负载，ELF 解析需要单独检查。

在 `efi/` 目录执行 `scripts/run.sh debug`，另开终端运行 `gdb -x scripts/debug.gdb`。按本次 `IMAGE.BASE` 加载调试符号。并行启动同一测试会争用变量文件和调试端口。

## MS01 场景

`python3 ms01/build_coverage.py` 更新场景映射，`python3 ms01/run.py --group all` 运行聚合检查。一次只启动一个聚合任务。检查 `ms01/evidence/aggregate` 中报告和场景的 `runId` 一致。`running` 表示证据未完成，`partial-blocked` 表示部分项目受阻。历史分页补充测试和 NMI UART 预算测试的限制见 `git show 8055ef07:ms01/SUPPLEMENT_R2.md` 和当次报告。

## 多槽验收

离线回归与实际启动分开执行。下面前两条使用模拟串口。后两条分别连接已启动的双槽和三槽环境，要求独立运行目录和 `serial.sock`，参数须与实际配置一致。

```sh
python3 -B experiments/m5-multi-vm/test-check-pair.py
python3 -B experiments/m6-smp/test-check-pool.py
python3 -B experiments/m5-multi-vm/check-pair.py "$PAIR_RUN" --ordinary
python3 -B experiments/m6-smp/check-pool.py "$POOL_RUN" --vcpus 1,1,1
```

检查各槽在线核列表、终端帧、跨槽磁盘隔离和逐槽暂停、恢复、销毁、重建。B 的临时文件应在 A 销毁后保留，在 B 重建后消失。最后核对 `MULTI.DRAIN` 页数恢复、`MGMT.EXIT` 成功并进入 `KRNL.IDLE`。Windows 生命周期检查不能证明桌面可用。Linux 图形交接要在 GOP 和来宾接管帧缓冲后分别采样。

## Nested 与 M4 种子

先检查 L1 的在线 CPU 列表、MADT、CPUID 和各 vCPU 的 APIC ID 一致。M4 长模式探针使用 64 MiB 种子，SHA-256 为 `0a20bfaa0abb3a85716bcd5793d6ec6bba3fc17e501f386e63ad4eac9ab1b3c4`。在对应运行目录执行 `python3 experiments/m4-linux-kvm/check-switch.py RUN_DIRECTORY --long-mode`。L2 应依次输出 A、B，再以 HLT 退出。检查 RIP 为 `0x18`，R8 和 RAX 都为 `0x1234567800000042`。

## 旧入口与历史资料

依赖旧直启实现的 EFI 诊断返回 77，按跳过处理。独立负载仍可通过 `cmake --build build/efi-tests --target guest-payloads` 构建。单独生成 ELF 不能证明旧整机环境仍可启动。

[M2 快照](experiments/m2-snapshots/README.md)中的原文由[校验清单](../experiments/m2-snapshots/SOURCE-SHA256SUMS)引用。其路径以当时源码布局为准。其余实验、故障分析与历史构建命令可从清理前的版本查阅。

```sh
git ls-tree -r --name-only 8055ef07 -- docs hvpp/docs experiments tests/virtio_ro
git show 8055ef07:experiments/l1-smp/README.md
git show 8055ef07:experiments/m4-linux-kvm/README.md
git show 8055ef07:host/README.md
```
