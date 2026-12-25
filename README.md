# Syle

重新梳理项目时，可从[架构阅读指南](ARCHITECTURE.md)进入，按当前 M2 构建、启动链和 Guest 生命周期对照源码。

嵌套虚拟化各阶段的设计、计划和验收配置见[里程碑索引](docs/milestones/README.md)。

从 EFI 启动、从零构建的裸机 Hypervisor 项目。当前已实现第一阶段最小启动闭环：

```text
UEFI → efi 固件适配 → boot 解析配置 → EFI 启动菜单 → ExitBootServices
     → krnl → 自有页表/栈 → ELF 管理程序（Ring 3）→ 系统调用退出 → 内核 idle
```

新增只读 VT-x 能力检查，以及可选 VMXON/VMXOFF 和最小 VMCS/VMLAUNCH/VMCALL 诊断构建。
当前环境无 VMX，仅验证了不可用分支、编译和策略单元测试；尚未实测 VMX root 或 guest/VM exit。
guest 诊断共享内核地址空间，不提供隔离；Windows 引导和嵌套虚拟化仍未实现。详见 [VMX 状态](krnl/VMX.md)。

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
│   ├── boot.h             # V3 稳定数据交接（不含服务指针）
│   └── boot_platform.h    # 仅 Boot Services 存活期间使用的回调
├── krnl/                  # 内核入口、异常、地址空间与用户态切换、ELF 加载
└── user/mgmt/             # 独立 ELF 管理程序源码与链接脚本
```

`efi` 和 `boot` 组成 EFI 启动器；`krnl` 是独立的静态 ELF64 内核文件，
不再链接进 EFI 镜像。boot 校验 ELF、通过 EFI 申请指定物理内存并加载段，
退出 Boot Services 后跳到独立 `kernel_entry`，立即使用内核自己的启动栈。
管理程序也是独立 ELF，由 EFI 从启动设备读取、krnl 校验并装入用户页。

当前内核固定链接/装载于 **64 MiB (`0x04000000`)**，基础镜像最大跨度为 8 MiB。M2 普通 Linux 配置使用 16 MiB，Windows 或并行宿主配置使用 64 MiB。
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

基础镜像使用 CMake 3.20+、Ninja、x86-64 GNU 工具链和 GNU-EFI。从仓库根目录运行：

```sh
cmake -S efi -B efi/build/cmake -G Ninja -DEFI_PREFIX="${EFI_PREFIX:-/usr}"
cmake --build efi/build/cmake
ESP_DIR="$PWD/efi/build/cmake/esp" efi/scripts/run.sh
```

GNU-EFI 安装在独立目录时，将 `EFI_PREFIX` 指向含有 `include/efi` 和 `lib` 的前缀。发行版的库目录不同时可单独指定 `-DEFI_LIB=...`。ESP 包含启动器、内核、管理程序和 `boot.cfg`。修改配置后再次构建即可更新 ESP。

M2 的 Linux、Windows、SMP 和嵌套配置沿用 [m2/build.py](m2/build.py) 命令行，由它准备平台源码和固件输入，再调用 CMake + Ninja。构建选项见 [M2 说明](m2/README.md)。历史 Make 片段集中在 [experiments/efi-make](experiments/efi-make/)。诊断和测试镜像仍可在 `efi/` 中用 `make -f ../experiments/efi-make/Makefile smoke faults ring3` 等目标构建。

## 验证

```sh
krnl/tests/memory.sh
boot/tests/policy.sh
boot/tests/kernel_elf.sh "$PWD/efi/build/cmake/esp/syle/krnl.elf"
# ELF 加载器宿主测试
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  krnl/boot/user_elf.c krnl/tests/user_elf.c -o /tmp/syle-elf-test
ASAN_OPTIONS=detect_leaks=0 /tmp/syle-elf-test efi/build/cmake/esp/syle/mgmt.elf
# 以下在 efi/ 中、source scripts/cloud-env.sh 后执行
python3 tests/boot_chain.py
python3 tests/kernel_memory.py
tests/smoke.sh
tests/ring3.sh
python3 tests/debugger.py
python3 tests/display_faults.py
tests/console_memory.sh
```

验证范围是 QEMU TCG + OVMF，不代表真机、VMX、GPU 接管或 Windows 已验证。
程序退出后内核停在 idle，不代表已经有调度器。当前无抢占、堆分配器、进程恢复、
运行时文件系统、交互 shell 或管理 VM 的接口。内核现在有保守物理页分配器和早期 4 KiB 页表，
text RX、rodata RO/NX、data/stack RW/NX、空页不可访问，用户态继承这些 supervisor
映射。仍不是生产级安全边界，未支持多核、动态映射回收或任意固件缓存策略。
不回收固件内存，保守保留原映像及启动分配；管理程序仅支持明确受限的 ELF ABI。

详情：[boot](boot/README.md)、[用户态 ELF](krnl/USER_ELF.md)、
[诊断 Ring 3](krnl/RING3.md)、[EFI 验证记录](efi/VERIFICATION.md)。
