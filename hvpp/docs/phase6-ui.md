# M24 三槽管理与验收

| 路径 | 归属与边界 |
| --- | --- |
| `user/mgmt/firmware_multi.inc`、`user/mgmt/tests/firmware_multi.c` 与 `user/mgmt/tests/firmware_lifecycle.sh` | Ring 3 选择槽位、发送命令、轮询终端与管理模拟测试 |
| `krnl/user/ring3.cpp` | Ring 3 调用分派，生命周期与调度归 VMM |
| `experiments/m6-smp/check-pool.py` 与 `test-check-pool.py` | 串口验收与离线回归，启动器由主任务维护 |

保留现有入口和双槽测试。本阶段没有迁移或退役文件。

## 手动操作

同时启用 `SYLE_MULTI_VM` 和 `SYLE_VM_POOL` 时，`a`、`b`、`t` 分别选择 A、B、C，初始选择 A。`SYLE_POOL_C=0` 时提示 C 已禁用。`c` 创建普通来宾。启用 `SYLE_NESTED_VMX` 后可在 A 或 C 按 `n` 选择 Nested。`s` 启动或恢复，`p` 暂停，`i` 接入所选终端，Ctrl-] 退回管理器。`d` 销毁，若失败则保留句柄供重试。创建失败且被隔离的槽位用 `r` 回收。`q` 按 C、B、A 逆序释放并退出。

`CREATE_TERTIARY` 和 `REAP_TERTIARY` 的编号为 29 和 30。单槽运行时调用 `STEP`，多槽调用 `ROUND_POOL`（31），句柄为 0，参数为全部运行槽的位掩码，A、B、C 分别占 1、2、4。管理器在掩码变更后首次执行成功时报告 `M6 mask N`。未启用池的双槽仍使用 `ROUND`（28）和 M5 消息。

## 串口验收

旧 `efi/build/m4-long64/seed.img` 中偏移 2147840 处的内核与 `efi/build/m4-kvm-l1/objects/arch/x86/boot/bzImage` 逐字节相同。对应配置关闭了 SMP，启动参数含 `noapic acpi=off`。所有 Linux 槽均使用 `sh experiments/m6-smp/build-seed.sh` 生成的 SMP 种子，保留 M4 long-mode 探针。每代 Linux 的 init 从 `/sys/devices/system/cpu/online` 读取 `SMP_ONLINE`。客户端检查完整列表，例如 4 核要求 `0-3`。

每次从带 `serial.sock` 的全新运行目录选择一条命令。`--vcpus` 须匹配镜像构建配置，C 为 0 时跳过 C。`--timeout` 单位为秒，分别用于连接和每个预期标记。

```sh
python3 -B experiments/m6-smp/check-pool.py RUN_DIRECTORY --vcpus 2,2,0
python3 -B experiments/m6-smp/check-pool.py RUN_DIRECTORY --vcpus 1,2,1 --nested
python3 -B experiments/m6-smp/check-pool.py RUN_DIRECTORY --vcpus 1,1,1 --dual-nested
python3 -B experiments/m6-smp/check-pool.py RUN_DIRECTORY --vcpus 4,2,1 --windows --nested --timeout 300
```

`--windows` 仅检查 A 的管理生命周期，不验证 Windows 桌面、系统内在线 CPU 数或登录。`--nested` 验证初代 A 的 L2 两次 OUT、HLT、寄存器和探针返回值。与 `--windows` 同用时改为初代 C，必须启用 C。重建均使用普通配置。每个 Linux 终端独立执行命令，B 的临时文件应在 A 销毁后仍可读，在其他 Linux 和重建的 B 中均不可读。客户端逐槽暂停、恢复、销毁、重建，退出时要求唯一 `MULTI.DRAIN` 的页数恢复到基线、唯一 `MGMT.EXIT` 成功并进入 `KRNL.IDLE`。启动器单独检查调度计数。原始日志为 `serial.log`，各槽解码日志为 `guest-A.log` 等。

`--dual-nested` 要求 A 和 C 均为 Linux，初次创建和重建均启用 Nested。分别销毁 A、C 后，另一台来宾重新执行 L2 探针，退出码为零才继续。

## 本地验证范围

`sh user/mgmt/tests/firmware_lifecycle.sh` 通过 ASan/UBSan 模拟系统调用，覆盖创建隔离、重试、三槽重建、掩码和终端。`python3 -B experiments/m6-smp/test-check-pool.py` 使用分片串口模拟双槽和三槽，含错误在线数、串口帧、退出状态和页数的反例。上述验证不证明整机启动、硬件并行或物理 VMX 执行成功。
