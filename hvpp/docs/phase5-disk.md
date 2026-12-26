# M17 / M20 第二台 Linux 的启动盘

## 修改前的所有权核对

| 路径 | 现有责任 | 多 VM 配置的交接方式 |
|---|---|---|
| [m2/run.py](../../m2/run.py) | 从 seed 构造 ESP 与独立的主盘，按配置选择 raw、qcow2 或 USB | 新增只读来源 `--second-seed`。在独立的运行目录内复制到 ESP。主盘仍使用原生驱动 |
| [EFI loader](../../efi/src/main.c) | 在 ExitBootServices 前读取载荷，向内核移交保留的物理范围 | 在 4 GiB 以下单独保留 `EfiLoaderData`，容纳 64 MiB 原始镜像与同容量易失写入区。失败时在退出启动服务之前归还 |
| [启动记录](../../include/syle/boot.h) | V4 记录已有主盘载荷、固件与内核区间 | 仅 `SYLE_MULTI_VM` 配置附加镜像和写入区范围。加载器和内核必须一致启用。普通配置大小与字段不变 |
| [内核入口](../../krnl/boot/main.cpp) | 检查启动记录，建立 PMM 与页表，连接主盘 | 在移交第二块盘前确认地址范围、映射与 EFI 保留类型。PMM 只使用 EFI ConventionalMemory，写入区和种子由内核保留到主机退出 |
| [主机块设备](../../krnl/devices/host_block.c) | 独占主盘的 ATA 或 USB 绑定。通用 close 回调成功后清空绑定 | 第二块盘提供单独的同步 `host_block_binding`，不触碰主盘的选择、缓存、关闭回调或持久化策略。每个扇区首次写入前读取种子，写入后读取私有副本 |

只有 Host Glue 可以序列化取得和关闭第二块盘。Guest 只通过虚拟块设备访问扇区。暂停恢复保留同一代写入，销毁后重建从原始种子恢复。不会向宿主文件回写。EFI 系统分区仍以只读方式交给 QEMU。镜像和写入区不增加内核 ELF 大小。

## 接口与资源边界

`m2/build.py --multi-vm` 生成 `multi-vm` 配置标记。此时 [运行入口](../../m2/run.py) 增加 512 MiB 主机内存，`--second-seed` 省略时从 `--seed` 单独复制。若主盘是 Windows 的 qcow2 文件，仍应为第二台 Linux 提供完整的 64 MiB raw 镜像。主盘不能指向任一个种子，包括硬链接。单机配置拒绝 `--second-seed`。

EFI 需要在低 4 GiB 申请连续 128 MiB。镜像不是恰好 64 MiB、内存不足或保留范围校验失败时终止本次引导。第二台 Linux 的存储固定为 131072 个 512 字节扇区，写入状态占用 16 KiB 位图。重新绑定时清空位图，不承诺擦除物理内存。

[host_second_disk_bind](../../krnl/boot/second_disk.h) 要求空闲的 `host_block_binding`，用 `store.read/write` 同步读写。暂停只调用 `store.flush(store.ctx)`，不释放绑定。`service` 为空。销毁时调用 `host_block_close`。这块盘不占用主机 ATA、USB 控制器，也不注册新的直通设备。

## 独立验收

- `sh boot/tests/second_disk.sh` 以 ASan 和 UBSan 验证 PMM 两侧相邻可分配页、拒绝错误类型和重叠区间、两种绑定互不干扰、全盘写读和重新绑定恢复种子。未单测 LSan。
- 在 `b685033a` 的独立构建中加入多 VM 构建开关与双盘引导改动。QEMU TCG + OVMF 的单核 Linux 和双核 Windows 4096 MiB 配置均出现 `BOOT.SECOND_DISK_READY`、`KRNL.PMM_READY` 和 `KRNL.SECOND_DISK_RESERVED`。此项只验证 EFI 与内核交接，未验证来宾系统启动或物理硬件。
