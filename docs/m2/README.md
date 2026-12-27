# 来宾运行手册

[首页](../README.md) · [验证指南](../TESTING.md) · [启动参数](../krnl/README.md)

## Linux 单机

在支持嵌套 VMX 的 Intel KVM 宿主上从仓库根目录执行。将大写参数换成实际路径，构建和每次运行都使用新目录。来宾固件与外层 QEMU 的固件变量文件分别提供。

```sh
python3 m2/build.py NEW_BUILD GNU_EFI_PREFIX GUEST_OVMF_CODE GUEST_OVMF_VARS
python3 m2/run.py NEW_BUILD NEW_RUN --seed SEED_DISK --disk WRITABLE_DISK --vars HOST_OVMF_VARS
```

首次运行从种子复制可写盘。后续运行可复用这块盘验证持久化。`--display gtk` 打开图形窗口，`--socket` 将管理串口交给外部客户端。单机 `--check` 会向 `/persist/probe.txt` 写入标记，验证空闲、暂停恢复、冷重建和资源回收。需要保护原盘时使用独立副本。

| 单机按键 | 操作 |
|---|---|
| `v` | 在支持动态配置的菜单中设置创建宽度 |
| `c` / `n` | 创建普通来宾或启用 Nested 的来宾，后者要求 `--nested` 构建 |
| `s` / `p` | 启动、恢复或暂停 |
| `a` / `Ctrl-]` | 接入来宾串口或返回管理菜单 |
| `d` / `q` | 销毁当前来宾或清理后退出 |

## 多槽管理

启动时可加 `--host-cpus 2 --vm-pool 1,1,1`。B、C 通过 `--second-seed` 使用只读种子和独立临时写层，默认取 `--seed`。多机需要串口，不能用 `--check` 或 `--no-serial`。固定双核的 `--domain-probe` 与 `--vm-pool` 互斥。

ESP 可选 `syle/runtime.cfg` 是单行 ASCII，五个十进制数以单空格分隔，末尾可无换行或使用 LF、CRLF。整条记录优先于 `boot.cfg` 的非零 `host_cpus` 和加载器默认值。无效配置拒绝启动。`hosts=0` 自动发现，`1` 使用 BSP，其他值要求有足够的宿主 CPU。

|menu hosts A B C|行为|
|---|---|
|`0 1 2 0 0`|单机默认 2 vCPU，单核分时执行|
|`1 0 4 0 0`|单机默认 4 vCPU，创建前可按 `v` 选择 1–128|
|`2 2 1 1 0`|M5 双机，最多 2 个宿主核|
|`3 2 1 1 1`|M6 三机，C 为 0 时启用两机，最多 4 个宿主核|

在 [M2 启动命令](../m2/README.md) 后附加 `--host-cpus 2 --vm-pool 1,1,1` 即可覆盖同一构建的默认配置。`--vm-pool A,0,0` 选择菜单 0，非零 B 选择菜单 3。单机上限 128，超订或超过 32 个 vCPU 时沿用 VM 内分时路径。多机每槽宽度必须容纳于在线核，冲突时分轮。静态上限为三槽，启动时按连续非零宽度注册，运行期间可独立销毁和重建已注册的槽。增加可用槽数需要重新启动，以便 EFI 为 B/C 的只读种子和独立写层预留空间，单、双、三槽分别额外预留 0、128、192 MiB。

管理调用 34 返回 `menu | (slots << 8)`。调用 32 和 33 分别按从零开始的槽号创建和回收，CREATE 参数为 `profile | (vcpus << 8)`，数量 0 使用该槽启动默认值。后续操作使用返回的正句柄。B 仅允许普通来宾，A/C 的 Nested 创建需要对应构建能力。多机菜单用 `a/b/t` 选槽、`1–4` 指定下次创建宽度、`0` 恢复默认。活跃 Nested vCPU 保持创建时的核归属。工作回执缺失时先排空再复用，宿主会话打开与关闭也需确认 AP 已退役。

多槽时 `a`、`b`、`t` 选择 A、B、C，`i` 接入当前终端，`Ctrl-]` 返回管理。`d` 销毁失败时保留句柄重试，`r` 回收创建失败后被隔离的无句柄槽。`q` 逆序释放已启用的槽。测试命令见[多槽验收](../TESTING.md#多槽验收)。

## Windows 磁盘

Guest disk requests go to the supplied qcow2 through Syle's virtio-blk device.

```sh
python3 m2/build.py NEW_BUILD GNU_EFI_PREFIX GUEST_OVMF_CODE GUEST_OVMF_VARS --windows
python3 m2/run.py NEW_BUILD NEW_RUN --seed SEED_DISK --disk WINDOWS_COPY.qcow2 --disk-format qcow2 --disk-snapshot --vars HOST_OVMF_VARS --display gtk
```

For the four-core Windows profile, append `--vcpus 4 --memory-mib 4096 --host-parallel`
to the build command. The same runner reads that profile, reserves 5 GiB for
the outer VM and pins its execution threads to four distinct physical cores.
Windows receives 4 GiB of RAM. In a cold boot, the Windows kernel reported
four active processors and 1,046,594 physical pages (3.99 GiB).

For nested VMX in the fixed four-core profile, also pass `--nested` at build time.
At the serial menu, press `n` to create the nested guest and `s` to start it.
The local launcher selects this build with `./dev.sh --nested` and accepts
`--persist` to write to the saved Windows disk.

管理串口连接 Windows 时，来宾端使用 COM1（0x3f8、IRQ4）。每次只允许一个客户端使用管理套接字。使用 `--socket` 启动并进入来宾终端后再接入客户端。断开连接不会停止来宾。需要完整串口实验流程时查阅 `git show 8055ef07:m2/windows/SERIAL.md`。

The [desktop capture](windows/explorer-desktop.png) records one historical boot.
For a live four-vCPU sample, supply the matching ELF, QMP socket and calibrated host TSC frequency in Hz.

```sh
python3 m2/windows/round_profile.py "$elf" "$qmp" --tsc-hz "$hz" --check-ipi
```

## 调试与性能采集

### Syle 内核调试器

运行 `./dev.sh --nested --debug`。启动脚本会用当前源码构建四核 Syle，并在内核启动后通过宿主管理串口显示 `syle-kdb>`。用 `m2/build.py` 构建其他配置时加上 `--kernel-debug`，即可在同一个管理串口使用调试器。

| 命令 | 作用 |
| --- | --- |
| `regs` | 查看停止时保存的 Syle CPU 寄存器 |
| `bt` | 查看 Syle 调用栈的返回地址 |
| `stack` | 查看已注册的 Syle 内核栈内容 |
| `break nested` | 在嵌套配置中设置一次性断点，于下一次 L2 VM exit 分派前停住 |
| `break nested msr` | 在下一次 L2 的 MSR 读写退出时停住，用 `vm` 查看 MSR 编号和 RIP |
| `vm` | 在嵌套断点查看 L1 vCPU 编号、L2 RIP 和退出信息。在受管运行失败时查看 Syle 源码行号和可用的 VMCS 字段 |
| `pt <根表GPA> <Windows虚拟地址>` | 从 L1 的四级页表根逐级读取，显示表项地址、原值、叶大小和 L1 GPA |
| `ept <根表GPA> <L2物理地址>` | 遍历 Windows 驱动在 L1 RAM 中建立的四级 EPT，可检查尚未用于 VM entry 的表 |
| `continue` | 从主动断点恢复。受管运行失败时继续原有错误处理和清理流程 |
| `halt` | 让当前 CPU 保持停止 |

在启动断点输入 `break nested` 和 `continue`，然后用管理菜单创建并启动嵌套来宾。命中断点时输入 `vm`、`bt`，再输入 `continue` 恢复执行。Syle 内核遇到无效指令、一般保护异常或页错误时也会进入只读调试会话。致命异常现场只能检查或停机。

当前断点位于 Syle 预设的执行位置。调用栈显示地址，可用同一次构建的 `source/efi/build/krnl-firmware-disk.elf.debug` 和 `addr2line` 定位源码。需要从复位入口使用外部 GDB 时，运行 `./dev.sh --nested --gdb`，然后执行启动器打印的连接命令。

页表命令可在受管 VM 失败或嵌套退出断点使用。参数以十六进制输入，根表参数取 CR3 或 EPTP 的页基址（去掉低 12 位标志）。例如在上述 v4 蓝屏记录对应的现场，`pt 1ae000 ffff9502c2dfd000` 可查 Windows 为 EPT 根表分配的虚拟页；再以得到的 L1 GPA 为根，对内层物理地址 `1000` 执行 `ept`。每一级会显示原始表项，即使后续表项缺失也能看到中断位置。结果是逐项读取的结构观测，不模拟硬件权限检查，也不冻结其他 vCPU。

### VMX 运行时性能统计

运行以下命令采集开发版 Windows 虚拟机的串口日志。`--perf` 自动重新构建，支持同时指定 `--nested`。其他配置可在 `m2/build.py` 加 `--perf`，或在 UEFI runtime 的 CMake 配置中加 `-DSYLE_PERF=ON`。默认关闭详细计时，保留原有 `PERF ms=` 和 `PERF(PAR)` 日志。

```sh
./dev.sh --perf 2>&1 | tee perf.log
python3 tools/vm_perf.py perf.log
python3 tools/vm_perf.py perf.log --json > perf.json
```

每个 VM 单独计时。BSP 在同一批 VM 的所有 worker 和内部 vCPU 轮次结束后，以共同的截止时间检查约 5 秒的窗口，并按槽位依次输出。Guest 自行关机时保留刷盘结束时间，等整批执行完成后再输出。若等待超时，BSP 会等到确认所有 worker 退出后再发布。管理端停止或销毁时也会输出剩余窗口。

`PERF.WINDOW` 标记槽位、创建代次、起点、墙钟时长和 TSC 频率，随后是 `PERF.HOST`、每个 vCPU 一行 `PERF.CPU` 和 `PERF.END`。解析器也接受包含这些记录的 `SYLELOG1`，遇到损坏或不完整窗口会提示并跳过。新开关不启用 ESP 自动持久化。配置主机测试后可运行 `ctest --test-dir <构建目录> -L performance --output-on-failure` 验证窗口发布、解析和 VMX 入口观测。

| 指标 | 计时范围 |
|---|---|
| `prepare_ms` | 本核进入 `run_cpu` 或 `run_in_round` 到调用 VMX `session::enter`，含准入、定时器、中断准备和切换前状态保存 |
| `guest+switch_ms` | VMX `session::enter` 整段，含 Guest、软硬件进出切换以及外层调度造成的停顿 |
| `post_ms` | VMX 返回到本核执行调用结束，含状态恢复、退出解码及同步设备处理，扣除 `relock_ms` |
| `relock_ms` | 并行执行退出后重新获取协调锁的耗时 |
| `acquire_ms` | 并行循环开始时获取协调锁的耗时，也包括未调度成功的循环 |

`share` 是 Guest 加切换时间在前四项之和中的占比。仅统计已确认发生 VM Exit 的有效执行步。`skipped` 包括未进入、VM Entry 失败或无法确认退出原因的调用，耗时见 JSON 的 `skipped_ms`。`invalid` 是时序异常的样本数。`wall_ns` 包含管理循环和空闲间隔，各 vCPU 可以重叠，不能把各核耗时之和解释为墙钟时间。

退出表按 `post_ms` 降序排列。`xN` 使用 Intel VMX 基本退出号，`x80` 汇总 80 及以上编号。LAPIC、IOAPIC、HPET 仅细分有有效 GPA 的 EPT violation。每项三元组为次数、累计 TSC ticks、最大 ticks。宿主表中 `dispatch` 和 `join` 是提交与等待 AP 的调用耗时，`remote` 包含整个远程单步。`poll` 是固件设备轮询，`display` 是 RAMFB 提交，`shootdown` 是广播 INVEPT 调用。VirtIO 的 `notify` 可包含 Guest 内存搬运 `memory` 和后端 `read/write/flush`，批量传输算一次调用。宿主各项可能彼此嵌套，也可能包含在退出处理中，不能相加。

详细计时使用带 LFENCE 的 RDTSC，沿用宿主检测的频率。CPUID 缺少校准信息时可能使用基频或 2 GHz 回退值。串口同步输出和打点本身会影响负载，`log_ms` 估算本窗口报告的输出耗时。比较优化前后请使用相同配置、负载和日志通道。运行 `sh krnl/tests/vm_perf.sh` 可用合成时序验证统计和解码，`CXX='g++ -DSYLE_PERF' sh hv/tests/hv_core_design.sh` 验证模拟 VMX 入口。
