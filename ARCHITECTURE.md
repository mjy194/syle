# Syle 架构阅读指南

重看当前开发路径，建议先读 [dev.sh](dev.sh)、[M2 构建器](m2/build.py) 和 [Guest 控制状态机](hv/guest_control.c)。三者分别回答“启动哪个镜像”“镜像用了哪套实现”和“谁可以在什么状态下操作 Guest”。根 README 的最小闭环适合了解 EFI 启动基础；Windows、SMP、嵌套运行的配置和分项验收记录见 [M2 说明](m2/README.md)。

追踪嵌套 EPT 的设计演进时，按编号查阅[里程碑索引](docs/milestones/README.md)。

## 一、运行时有哪些参与者

```text
开发机上的 dev.sh → m2/run.py → 外层 QEMU/KVM
                                     │ 提供机器、固件和磁盘
                                     ▼
UEFI → Syle EFI 启动器 → ExitBootServices → Syle 内核（Ring 0）
                                              │ 加载独立 ELF
                                              ▼
                                      Syle 管理程序（Ring 3）
                                              │ CREATE / START / STEP / STOP …
                                              ▼
                               内核 Guest 控制状态机 → 固件 Guest 后端
                                                         │
                                             vCPU 执行、内存与设备
                                                         ▼
                                                Guest OVMF → Guest OS
```

图中有两次固件启动。外层 UEFI 加载 Syle，内层 OVMF 运行在 Syle 管理的虚拟机中，从来宾可见的磁盘引导操作系统。Ring 3 管理程序属于 Syle，负责接收操作、持有 Guest 句柄和驱动生命周期。真机启动时，外层机器和固件由硬件提供。另有一条独立的 [host/](host/README.md) 路径，在已有 Linux 或 Windows 中加载驱动，共用 VMX 生命周期自检代码；当前开发脚本启动 Guest 走上图的 EFI 路径。

## 二、从启动追到一次 Guest 执行

| 阅读顺序 | 源码入口 | 重点看什么 |
| --- | --- | --- |
| 1. 固件交接 | [EFI 入口](efi/src/main.c)、[启动菜单](efi/src/menu.c)、[boot 策略](boot/boot.c)、[交接结构](include/syle/boot.h) | EFI 侧提供文件、内存和固件协议，boot 层处理配置与启动选择。内核通过 boot info 接收内存图、映像范围、帧缓冲和 ACPI 等数据。当前内核入口识别 V4。 |
| 2. 内核接管 | [汇编入口](krnl/entry.S)、[x86-64 异常初始化](krnl/arch/x86_64/exceptions.c)、[syle_main](krnl/main.cpp) | 校验交接数据，初始化物理页分配器和页表。managed 固件配置还会绑定磁盘映像，按配置绑定显示，注册 Guest 后端，最后进入 Ring 3。 |
| 3. 创建与驱动 Guest | [交互管理程序](user/mgmt/firmware_manual.c)、[公共 ABI](include/syle/guest_control.h) | 从菜单的 create 开始跟踪句柄。start 后，管理循环反复发出 STEP，同时处理控制台。暂停、继续和销毁都通过这个边界。 |
| 4. 校验并分发请求 | [Ring 3 分发](krnl/ring3.c)、[控制状态机](hv/guest_control.c)、[后端接口](hv/guest_control.h) | 对照 START 和 STEP 的前置状态，再看 owner 退出时的资源释放。这里区分管理请求的合法性与底层执行机制。 |
| 5. 跟进后端 | [注册和生命周期实现](hv/runtime/firmware_runtime.cpp)、[M2 固件执行代码](m2/platform/hv/firmware_ovmf_quiet_observe.c)、[vCPU 实现](m2/platform/hv/linux_vcpu_native.c) | 从 firmware_managed_install 找到 fmg_ops，再沿具体回调追踪。文件名含 observe，但该翻译单元也包含 managed 后端和按配置启用的执行逻辑。 |

EFI 加载器与 boot 层通过 [boot_loader.h](include/syle/boot_loader.h) 协作。EFI 提供文件读取、内存分配和退出固件的回调；boot 层负责限长读取、ELF 校验装载以及最终内存图的重试与清理。内核接收的数据布局由 [boot.h](include/syle/boot.h) 定义。

## 三、按问题进入子系统

| 设计问题 | 源码落点 | 阅读边界 |
| --- | --- | --- |
| 内存由谁管理？ | [内核物理内存](krnl/memory.c)、[内核页表](krnl/paging.c)、[固件 Guest 内存](hvpp/mach/firmware_memory.cpp)、[M2 MMIO 处理](m2/platform/hv/firmware_mmio_memory.c) | 先区分 Syle 自身的地址空间、Guest 可见的物理布局和设备窗口，再追映射关系。 |
| Guest 的磁盘请求落到哪里？ | [virtio-blk](krnl/virtio_blk/)、[M2 磁盘代码](m2/platform/hv/firmware_disk_observe.inc)、[运行器](m2/run.py) | 从 Guest 可见的块设备追到后端，再对照运行器传入的 seed、可写盘和快照参数。 |
| 多核和嵌套在哪里接入？ | [并行宿主执行](m2/platform/hv/firmware_host_parallel.inc)、[AP 启动与运行时](hv/runtime/firmware_runtime.cpp)、[嵌套 VMX 模型](hv/nested_vmx.c)、[嵌套 EPT](hv/nested_ept.c) | 先在构建器确认 host-parallel、vCPU 数量和 nested 的组合，再读相应实现。宿主 CPU、普通 Guest vCPU 和嵌套 Guest 属于不同执行层级。 |
| Windows 配置在哪里改变虚拟硬件？ | [Windows 平台输入](m2/windows/)、[IRQ 处理](m2/platform/hv/firmware_windows_irq.inc)、[构建器](m2/build.py) | 构建阶段生成 ACPI 数据、选择内核宏与对象；运行阶段由相应的中断和设备代码实现 Guest 可观察的行为。 |

## 四、如何还原实际构建

1. [dev.sh](dev.sh) 默认选择已有 Windows 构建目录并交给运行器。指定原生内核调试时，脚本调用 M2 构建器生成新镜像。阅读某次运行前先确认镜像来源，已有镜像可能早于工作树修改。
2. [m2/build.py](m2/build.py) 把 efi、boot、krnl、include、user 复制到输出目录的 source 树，再将 [m2/platform](m2/platform/) 合并到这棵树。同路径文件以覆盖后的内容参与构建。CMake 直接编译 firmware_manual.c 作为交互管理程序。
3. [顶层 CMake 工程](CMakeLists.txt) 引入 [EFI 子工程](efi/CMakeLists.txt)，后者定义启动器、内核和管理程序。[M2 构建规则](cmake/M2.cmake) 列出实际链接的源文件、按文件启用的宏和可选配置。构建器通过 CMake 缓存传入选项，由 Ninja 在 source/efi/build 中生成产物。历史快照和诊断目标仍保留各自的 Make 入口。

## 五、评审时优先看的边界

- **基础源码与配置覆盖。** 同一源码相对路径可能对应两份实现。适合先核对 M2 覆盖了哪些文件、差异属于平台适配还是通用行为，再决定代码应归属哪一层。
- **控制状态与硬件资源。** 把控制状态机的 create、start、stop、release 与后端相应回调并排阅读，逐项核对谁持有 vCPU、映射和设备，以及准备中途失败或管理程序退出时由谁释放。
- **固件执行与设备模型。** M2 的固件执行文件通过 include 组合了管理、设备和多核代码。评估拆分时先沿一个具体事件追踪状态读写，例如一次块设备请求，再判断哪些状态应随设备、vCPU 或整台 Guest 存活。

这轮静态盘点中，krnl 约 8.6 万行，efi 约 2.1 万行，m2 和 experiments 各约 1.15 万行。口径为工作树内 Git 已跟踪及未忽略的 C、头文件、汇编、inc、Python、Shell、Make、ASL 和链接脚本物理行，包含测试；单个镜像只会选入其中一部分。查验行为时，[krnl/tests](krnl/tests/) 提供模块级用例，[efi/tests](efi/tests/) 覆盖启动和镜像场景，[M2 验收记录](m2/README.md) 按配置描述运行结果。
