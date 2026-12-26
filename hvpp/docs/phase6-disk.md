# M21 三槽磁盘归属

基线 `bb7b3e8a`，变更前核对如下。无文件迁移或退役。

| 文件 | 责任 |
| --- | --- |
| `efi/src/main.c` | EFI 加载 Linux 种子、预留写入区、失败时释放 |
| `include/syle/boot.h` | EFI 到内核的磁盘区间契约 |
| `krnl/boot/main.cpp`、`second_disk.h`、`second_disk.inc` | 校验、保留、映射及绑定各槽磁盘 |
| `boot/tests/second_disk.cpp`、`second_disk.sh` 及相关测试 | 隔离与回滚验证 |
| `m2/run.py` | 读取构建标记并设置宿主内存 |

## 交接和释放

默认构建的启动结构不变。`SYLE_MULTI_VM` 的普通启动继续从 `disk2.img` 读取 64 MiB Linux 种子。双槽在 4 GiB 以下一次分配 128 MiB。再启用 `SYLE_VM_POOL` 时，同一笔 `EfiLoaderData` 分配扩大到 192 MiB，按种子、B 写入区、C 写入区排列，每段 64 MiB。C 的 CPU 数为零时仍预留容量，允许只绑定 B。

EFI 读取失败或首次尝试 ExitBootServices 前启动失败，按同一分配长度调用 FreePages，成功才清空全部区间。尝试 ExitBootServices 后失败仍沿用原有停机路径。内核校验整个连续区的范围、描述符覆盖、属性和其他启动分配的重叠情况。PMM 不回收这些页。

`host_second_disk_bind` 和 `host_third_disk_bind` 各自维护绑定状态和脏位图。未写扇区从同一只读种子读取，写入只落到本槽。关闭受阻时保留绑定，成功后可单独重建。重新绑定时清零本槽位图，旧写入不可见。

`vm-pool` 与 `multi-vm`、`host-cpus` 一同使用。启动器在双槽基础上增加 512 MiB，仍只复制一份辅助种子。

## 独立验证

`sh boot/tests/second_disk.sh` 跑双槽和三槽 ASan/UBSan 主机测试，含描述符缺页、区间别名、跨槽上下文、完整扇区写入、关闭受阻和乱序重建。`boot/tests/pool_launch.py` 在启动 QEMU 前截获命令并检查内存和镜像复制。以上测试不覆盖实际固件 FreePages、QEMU 启动或物理硬件。
