# Syle

重新梳理项目时，可从[架构阅读指南](ARCHITECTURE.md)进入，按当前 M2 构建、启动链和 Guest 生命周期对照源码。

嵌套虚拟化各阶段的设计、计划和验收配置见[里程碑索引](docs/milestones/README.md)。

从 EFI 启动、从零构建的裸机 Hypervisor 项目。当前已实现第一阶段最小启动闭环：

```text
UEFI → efi 固件适配 → boot 解析配置 → EFI 启动菜单 → ExitBootServices
     → krnl → 自有页表/栈 → ELF 管理程序（Ring 3）→ 系统调用退出 → 内核 idle
```

上图描述普通 EFI 镜像。Linux、Windows、SMP 和嵌套虚拟化运行时配置见 [M2 说明](m2/README.md)。
TCG 下的 VMX 诊断只覆盖能力不可用分支。

## Linux / Windows 宿主模块

`host/` 提供直接使用物理 VT-x 的 Linux 内核模块与 Windows WDM 驱动。
当前实现管理员触发的 VMXON、VMCS 和 VMXOFF 生命周期自检，尚未接入 Guest 执行。
构建、加载和验证范围见 [宿主模块说明](host/README.md)。

## 目录和职责

```text
syle/
├── efi/                   # UEFI 协议适配、目前共用的早期诊断、构建/QEMU
├── boot/                  # 独立于 EFI 类型的配置解析和启动策略
├── include/syle/
│   ├── boot.h             # V4 启动数据交接（不含服务指针）
│   └── boot_platform.h    # 仅 Boot Services 存活期间使用的回调
├── krnl/                  # 内核入口、异常、地址空间与用户态切换、ELF 加载
└── user/mgmt/             # 独立 ELF 管理程序源码与链接脚本
```

`efi` 和 `boot` 组成 EFI 启动器；`krnl` 是独立的静态 ELF64 内核文件，
不再链接进 EFI 镜像。boot 校验 ELF、通过 EFI 申请指定物理内存并加载段，
退出 Boot Services 后跳到独立 `kernel_entry`，立即使用内核自己的启动栈。
管理程序也是独立 ELF，由 EFI 从启动设备读取、krnl 校验并装入用户页。

当前内核固定链接/装载于 **64 MiB (`0x04000000`)**，普通和运行时内核的最大内存跨度为 64 MiB，包含 `.bss`。
若该范围被固件占用，明确失败，不覆盖保留区；没有重定位、KASLR 或任意地址加载。
默认 QEMU 曾验证 16 MiB 被 BootServicesData 占用并被正确拒绝，因此使用 64 MiB。

ESP 布局：

```text
EFI/BOOT/BOOTX64.EFI
syle/boot.cfg
syle/krnl.elf
syle/mgmt.elf
```

启动菜单从 ESP 的 `/syle/boot.cfg` 读取。全局 `title` 设置菜单标题，`default` 指定默认条目 ID，`timeout` 指定等待秒数。每个 `[entry ID]` 定义一项的显示名称、内核 ELF 路径和可选载荷。按数字选择，Enter 启动默认项。参见[配置示例](boot/README.md#配置)。
无输入接口自动默认；
缺配置使用默认值，配置错误则诊断停机。启动前的菜单由 [EFI](efi/src/menu.c) 展示。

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

运行时预设的 CTest 执行宿主契约。实际来宾验收见 [M2 说明](m2/README.md)。[M2 构建器](m2/build.py) 继续准备平台快照并调用 CMake。单独目标、诊断目录和历史实验状态见[迁移记录](hvpp/docs/cmake-migration.md)。

## 普通镜像的验证边界

QEMU TCG + OVMF 可验证普通启动、管理程序退出和内核 idle。物理 VMX、GPU 接管和 Windows 启动需独立验证。

详情：[boot](boot/README.md)、[用户态 ELF](krnl/USER_ELF.md)、
[诊断 Ring 3](krnl/RING3.md)、[EFI 验证记录](efi/VERIFICATION.md)。
