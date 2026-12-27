# 第七阶段运行时统一

## 修改前归属核对

基线 `3f3dfe1a`。以下为实现计划，验收结果另记。保持静态容量、无堆分配、失败保留所有权与可重试清理。

|阶段|基线归属|改动范围|
|---|---|---|
|M25|`krnl/cpu/`、`krnl/hv_host_smp.cpp`、`krnl/hv_host_runtime.hpp`、`krnl/hv_host_mach.cpp`、`cmake/uefi_runtime.cmake` 控制宿主核和工作线程|统一编入 SMP，实际在线核数决定执行路径，单核不启动 AP|
|M26|EFI、`include/syle/boot.h`、`m2/`、Ring3、`include/syle/guest_control.h` 提供启动与创建参数|允许在启动与创建时传入 vCPU 数，保留既有启动方式|
|M27|`hvpp/vmm.cpp`、`hvpp/vmm.hpp` 按构建选择管理槽和句柄；`krnl/boot/second_disk.inc` 持有独立磁盘|统一注册、句柄路由与回收，按运行时配置启用资源|
|M28|`hvpp/vmm/cpu_pool.hpp` 提供放置策略，Host Glue 持有工作回执，VM 与 HV 负责轮内执行和架构状态|动态宽度和在线核调度，保留 Nested 归属、超时排空与重建约束|

验收分结构与独立编译、宿主软件与镜像、真实硬件三层记录。保留单机、M5、M6 管理协议。只有确认工作已退役后才可重用槽位。

## 配置与生命周期

同一能力配置下，`HOST_PARALLEL`、`VCPUS`、`RUNTIME_VCPUS`、`MULTI_VM`、`VM_POOL` 仅选择 EFI 启动默认值。Nested 支持、Windows 内存规格和探针仍由构建选择。新管理镜像使用 V4 启动信息，需与配套加载器一起使用。

ESP 可选 `syle/runtime.cfg` 是单行 ASCII，五个十进制数以单空格分隔，末尾可无换行或使用 LF、CRLF。整条记录优先于 `boot.cfg` 的非零 `host_cpus` 和加载器默认值。无效配置拒绝启动。`hosts=0` 自动发现，`1` 使用 BSP，其他值要求有足够的宿主 CPU。

|menu hosts A B C|行为|
|---|---|
|`0 1 2 0 0`|单机默认 2 vCPU，单核分时执行|
|`1 0 4 0 0`|单机默认 4 vCPU，创建前可按 `v` 选择 1–128|
|`2 2 1 1 0`|M5 双机，最多 2 个宿主核|
|`3 2 1 1 1`|M6 三机，C 为 0 时启用两机，最多 4 个宿主核|

在 [M2 启动命令](../../m2/README.md) 后附加 `--host-cpus 2 --vm-pool 1,1,1` 即可覆盖同一构建的默认配置。`--vm-pool A,0,0` 选择菜单 0，非零 B 选择菜单 3。单机上限 128，超订或超过 32 个 vCPU 时沿用 VM 内分时路径。多机每槽宽度必须容纳于在线核，冲突时分轮。静态上限为三槽，启动时按连续非零宽度注册，运行期间可独立销毁和重建已注册的槽。增加可用槽数需要重新启动，以便 EFI 为 B/C 的只读种子和独立写层预留空间，单、双、三槽分别额外预留 0、128、192 MiB。

管理调用 34 返回 `menu | (slots << 8)`。调用 32 和 33 分别按从零开始的槽号创建和回收，CREATE 参数为 `profile | (vcpus << 8)`，数量 0 使用该槽启动默认值。后续操作使用返回的正句柄。B 仅允许普通来宾，A/C 的 Nested 创建需要对应构建能力。多机菜单用 `a/b/t` 选槽、`1–4` 指定下次创建宽度、`0` 恢复默认。活跃 Nested vCPU 保持创建时的核归属。工作回执缺失时先排空再复用，宿主会话打开与关闭也需确认 AP 已退役。

## 本轮验证

- 结构检查通过 `git diff --check`、`hv/tests/arch_closure.sh`，46 个虚拟化及 Host Glue C++ 单元以 `-O1` 和 `-O2` 编译并用 `ld -r` 合并，未见静态构造段或 C++ 运行库辅助符号。管理程序链接脚本限制 RX 页为 4096 字节。
- 软件检查通过 `krnl/tests/linux_host_contracts.sh`，覆盖 6320 个调度组合、重建亲和性、延迟回执、隔离重试及菜单模拟。四个公开预设和双机、三槽、并行 Linux、调试、探针构建通过。默认 Linux、双机、三槽、并行 Linux 的内核与管理 ELF 分别逐字节一致。另验证了关闭 Runtime 与 M2 的构建及传统 Make 构建。
- QEMU TCG 通过 Smoke 和 Ring3-0 至 Ring3-4。托管镜像在 TCG 下验证了三种磁盘预留和管理 ELF 加载，随后在 `FIRMWARE HV ENABLE FAILED` 停止。
- 2026-12-27 宿主机 QEMU KVM 复测使用同一份默认 Linux 构建和一次性快照。单机通过 5 秒和 130 秒空闲、暂停恢复、冷重建、持久化和资源释放。验收客户端保留 20 ms 发送间隔，同时接收异步输出，避免性能统计输出期间的串口断连。
- 使用 `experiments/m6-smp/build-seed.sh` 生成的种子盘，在两个宿主 CPU 上分别以 `--vm-pool 1,1,0` 和 `--vm-pool 1,1,1` 通过 Linux 独立命令、磁盘隔离、暂停恢复、逐台重建与回收。调度回执分别记录 5 和 15 次迁移，回收后分别恢复至基线 0x208 和 0x309 页。旧 M2 图形种子依赖 GOP，不能直接用于无显示设备的 B/C 槽。
- 这些 KVM 用例每台来宾均为单 vCPU。未覆盖裸机启动、来宾内再启用 Nested L2、VT-d 和物理 PCI 直通。
