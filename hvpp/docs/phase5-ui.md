# M18–M20 双槽管理和串口验收

## 迁移前文件归属

| 文件 | 当前职责与本阶段边界 |
|---|---|
| `user/mgmt/firmware_manual.c` | 现有手动管理入口。保留默认 M2 分支，`SYLE_MULTI_VM` 选择双槽管理分支。仅保存当前句柄与交互状态，生命周期由 VMM 决定 |
| `krnl/user/ring3.cpp` | 检查系统调用帧，白名单分发管理调用。新增操作仍通过 `hv_management_call`，不在系统调用层选择 VM |
| `experiments/m5-multi-vm/` | 使用专用 QEMU 串口套接字驱动管理命令，分别收集和校验两台来宾的输出 |

固定两个槽，各一颗 vCPU。主槽 A 沿用原创建调用，次槽 B 仅允许普通配置。内核和 Ring3 需同时使用 `SYLE_MULTI_VM`。构建开关、管理 ABI、VMM、磁盘和主机资源由各自的模块维护。

## 管理命令

初始选中主槽 A。选择槽位只影响后续指令。单槽运行时调用 `STEP`，双槽运行时调用 `ROUND(A, B)`。`M5 step A`、`M5 step B`、`M5 round` 在运行组合改变且调用成功后打印。返回关机或错误时，管理进程查询各运行槽的 `STATUS`，继续调度仍在运行的槽。

| 按键 | 操作 |
|---|---|
| `a`、`b` | 选择主槽、次槽 |
| `c` | 在所选空槽创建普通来宾 |
| `n` | 在启用 Nested 的主槽创建 Nested 来宾 |
| `s`、`p` | 启动或恢复、暂停 |
| `i`、`Ctrl-]` | 向所选运行槽发送按键、返回管理。输入传送失败时丢弃余下输入，直至收到 `Ctrl-]` |
| `d` | 销毁所选来宾，失败时保留句柄供重试 |
| `r` | 回收创建失败后隔离的无句柄槽 |
| `q` | 依次释放 B、A 并退出管理进程 |

例如 `ansbcs` 依次选择 A、创建 Nested、启动、选择 B、创建普通来宾并启动。再按 `ap` 暂停 A，按 `s` 重新加入双槽轮转。

两槽输出由 Ring3 经 `CONSOLE_RECV` 读取，按 `GUEST.A <hex>` 和 `GUEST.B <hex>` 逐帧编码，每帧最多 123 字节来宾数据。原始空字节、换行和管理文本均以十六进制传输，防止来宾串口伪造管理回执。帧边界与来宾换行无关。

## 自动验收

为每次测试创建全新运行目录。用 `m2/run.py --socket --disk-snapshot` 启动启用了双槽的镜像，使用 [M4 long64 种子](../../experiments/m4-linux-kvm/README.md#single-vcpu-64-bit-l2) 作为次槽 `--second-seed`。Linux 主槽也使用该种子和由其派生的磁盘。并行配置应及时连接串口，以免遗漏菜单。启动器及 QEMU 进程的等待和清理由调用方负责。

在仓库根目录按配置运行以下命令之一。

```sh
python3 -B experiments/m5-multi-vm/check-pair.py "$RUN_DIR" --rounds serial
python3 -B experiments/m5-multi-vm/check-pair.py "$RUN_DIR" --rounds parallel
python3 -B experiments/m5-multi-vm/check-pair.py "$RUN_DIR" --ordinary
python3 -B experiments/m5-multi-vm/check-pair.py "$RUN_DIR" --windows
```

默认要求首代 A 完成 L2 两次 OUT、HLT 和长模式寄存器检查。`--ordinary` 要求两槽均隐藏 VMX。`--windows` 只检验主槽管理生命周期与成功轮转，次槽仍须实际运行 Linux。两槽均要独立暂停、恢复、销毁和重建。脚本在 B 根写入随机命名的标记并同步，在 Linux A 中确认其不可见，B 暂停恢复后应仍能读取，B 从种子重建后标记应消失。退出时要求 `MULTI.ROUNDS` 计数非零，`MULTI.DRAIN` 页数恢复，管理进程状态为零。指定 `--rounds` 还要求只有所选路径计数非零。

运行目录保留 `serial.log` 原始串口及 `guest-A.log`、`guest-B.log` 两份逐槽解码输出。脚本拒绝覆盖旧日志。默认每条标记等待 120 秒，可用 `--timeout` 调整。

以下宿主回归无需 KVM。第一项以模拟系统调用执行生产管理循环，覆盖失败创建、回收、销毁重试、关机与输入失败。第二项使用分片串口模拟，验证三种管理场景、错误路径与回收检查。

```sh
sh user/mgmt/tests/firmware_lifecycle.sh
python3 -B experiments/m5-multi-vm/test-check-pair.py
```
