# Syle

Syle 是从 UEFI 启动的裸机虚拟机监控器。外层固件加载内核，Ring 3 管理程序通过系统调用创建和运行来宾。普通 EFI 镜像可以单独验证启动链。

| 我想做什么 | 从哪里开始 |
|---|---|
| 编译项目 | [本页构建命令](#构建与运行) |
| 找到代码入口和模块职责 | [系统架构](ARCHITECTURE.md) |
| 评审全仓库盘点、新版架构与门禁方案 | [全仓库盘点与新版架构及自动化门禁设计方案](REPO-AUDIT-AND-ARCH-GATE-DESIGN.md) |
| 调整启动菜单、内存或用户程序 | [启动与内核](krnl/README.md) |
| 跟踪硬件执行、VMCS 或资源回收 | [HV 类图与执行路径](hvpp/hv-classes.md) |
| 修改虚拟设备、I/O 或中断处理 | [VM 与设备](hvpp/vm-design.md) |
| 启动 Linux、Windows 或多台虚拟机 | [来宾运行手册](m2/README.md) |
| 选择测试、定位失败或查阅实验依据 | [验证指南](TESTING.md) |

## 构建与运行

从仓库根目录使用 CMake 3.21+ 预设、Ninja 和 x86-64 GNU 工具链。宿主测试需要 Python 3、Shell 和消毒器运行库，可独立于 GNU-EFI 运行。

```sh
cmake --preset host-tests
cmake --build --preset host-tests
ctest --preset host-tests -j4
```

GNU-EFI 安装在独立目录时，将 `EFI_PREFIX` 指向含有 `include/efi` 和 `lib` 的前缀，也可以单独指定 `EFI_INC` 和 `EFI_LIB`。运行 EFI 测试需要 QEMU 和 OVMF，按发行版路径导出配对的 `OVMF_CODE` 和 `OVMF_VARS`。

```sh
cmake --preset efi-tests -DEFI_PREFIX="${EFI_PREFIX:-/usr}"
cmake --build --preset efi-tests
ctest --preset efi-tests
# 只需普通镜像时，配置后可直接执行下面两行
cmake --build build/efi-tests --target image
efi/scripts/run.sh
```

四个运行时预设 `linux-default`、`linux-nested`、`windows-4vcpu-nested` 和 `runtime-smp-nested` 要求与 M2 哈希匹配的 OVMF 输入。以 Linux 为例，先导出上述固件路径，再运行以下命令。

```sh
cmake --preset linux-default
cmake --build --preset linux-default
ctest --preset linux-default
```

运行时预设的 CTest 只执行宿主测试。启动来宾前准备匹配的固件和磁盘，按[运行手册](m2/README.md)选择参数。
