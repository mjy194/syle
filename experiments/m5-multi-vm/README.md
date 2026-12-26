# 双 VM 组合验收

在仓库根目录运行。准备 [M4 的 64 MiB Linux 种子](../m4-linux-kvm/README.md#single-vcpu-64-bit-l2)、GNU-EFI 前缀和用于来宾的 OVMF CODE、VARS。外层 QEMU 使用 KVM、`/usr/share/edk2/x64/OVMF_{CODE,VARS}.4m.fd`，双核测试需要两个可用物理核心。`WIN_DISK` 指向无外部 backing 的独立 qcow2 镜像。

```sh
pair_test() {
    TMPDIR=/tmp python3 -B experiments/m5-multi-vm/run-pair.py \
        "$SEED" "$EFI_PREFIX" "$CODE" "$VARS" "$@"
}
pair_test --host-cpus 1
pair_test --host-cpus 2
pair_test --ordinary
pair_test --windows "$WIN_DISK"
```

启动器在临时目录构建，主盘使用 `--disk-snapshot`，B 盘在内存中写入，退出时清理运行目录。要保留日志或使用不同的次槽种子，按[手动流程](../../hvpp/docs/phase5-ui.md)分别启动和检查。主槽 Windows 配置使用 4096 MiB 和一颗 vCPU。次槽始终是普通 Linux。

验收脚本分别解码两路 UART。Linux 必须挂载根盘，普通模式隐藏 VMX，Nested 模式检查 L2 两次 OUT、HLT、RIP、R8 和 RAX。B 写入随机文件后只读重挂载，Linux A 打开同名文件应失败，B 在暂停恢复和 A 销毁后仍须读出内容。重建 B 后旧标记必须消失。结束时要求所选调度路径有成功轮次、其他路径计数为零、全部 VMX 会话已关闭、PMM 页数回到启动前基线、管理进程正常退出。

`--windows` 检查管理操作、并行调度、B 的 Linux 交互与两槽回收。该脚本不识别 Windows 登录界面。执行轮次受宿主负载影响，只用于确认实际调度路径。

无需 KVM 即可运行 `python3 -B experiments/m5-multi-vm/test-check-pair.py` 和 `sh krnl/tests/linux_host_contracts.sh`。宿主回归覆盖控制台分帧、句柄失效、迟到 AP、独立失败重试、PMM 回收、磁盘重置。物理 VT-x、VT-d、MSI/MSI-X 和 AMD SVM 仍待硬件验证。

## 实测记录

基线 `b685033a` 加第五阶段工作树，在 QEMU/KVM 下通过以下组合。每行记录一次完整运行，PMM 计数包括主机常驻页。两台 Linux 重建后均以普通模式进入 shell。

| 初始主槽 | 次槽 | 调度方式 | 成功双槽轮数 | PMM 启用前 → 关闭后 |
|---|---|---|---:|---|
| Nested Linux | 普通 Linux | 单核轮转 | 192562 | `0x206 → 0x206` |
| Nested Linux | 普通 Linux | 双核并行 | 183335 | `0x208 → 0x208` |
| 普通 Linux | 普通 Linux | 双核并行 | 47450 | `0x208 → 0x208` |
| Windows 11 快照 | 普通 Linux | 双核并行 | 21174 | `0x40e → 0x40e` |

另一次 Windows 11 快照与 Linux 并行观察在 B 进入 shell 后持续三分钟，共完成 504185 轮。每分钟通过 B 的串口发送命令并检查应答，暂停 A 后 B 继续响应。QMP 截图在第二分钟显示 Windows Welcome，第三分钟画面变暗，未确认桌面可用。恢复 A、依次销毁 B 和 A 后，主机页数回到 `0x40e`。

结构检查通过架构闭包、双槽 freestanding O1/O2 编译、部分链接和构造段与运行库符号检查。构建覆盖原有单槽、Nested、四 vCPU、动态 vCPU、Windows 调试、M4 双域探针、三种双槽镜像和关闭 UEFI Runtime 与 M2 的配置。TCG 通过 smoke、Ring3、SMP、SMP IPI。M4 KVM 普通入口和双域探针均通过 Nested → 普通 → Nested 的三代回归。
