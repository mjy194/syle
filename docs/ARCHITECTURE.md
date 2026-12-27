# Syle 系统架构

[返回首页](README.md) · [构建配置](../CMakePresets.json) · [开发约束](../AGENTS.md) · [全仓库盘点与新版架构及门禁设计方案](REPO-AUDIT-AND-ARCH-GATE-DESIGN.md)

## 一、当前所有权与调用方向

[宿主装配](../krnl/hv_host_mach.cpp) 连接机器装配、管理入口与物理服务。下面按职责列出代码入口。对象的持有关系和 C++ 头文件的依赖方向分别见 [HV 类图](hvpp/hv-classes.md) 与 [架构检查](../hv/tests/arch_closure.sh)。

| 层次 | 持有的资源与操作 | 跨层边界 |
|---|---|---|
| [VMM](../hvpp/vmm.cpp) | 协调对外的生命周期，持有 `hv`、`vm` 及 [内存和设备管理器](../hvpp/vmm/) | 通过注册的后端与服务申请宿主资源，失败时保留清理所需对象 |
| [Machine](../hvpp/mach/) | `mach`、`umach` 接受配置，通过桥接回调装配和拆除机器 | 平台相关的页分配、映像和硬件操作由宿主实现 |
| [VM](../hvpp/vm/vm.cpp) | 软件 `vcpu`、虚拟时钟、中断、设备路由、轮次选择与 INIT/SIPI 分派 | `vcpu` 借用 `vp`。`vmem` 维护 GPA 区域并使用受限视图，页表根属于域 |
| [HV](../hvpp/hv/) | `hv` 维护宿主能力和后端分派。`domain` 管理 `vp`、执行准入与私有 `slat`，按 [VMM 授权](../hvpp/vmm/memmgr.cpp) 校验每次映射。Intel 后端实现驻核 `session`、VMCS、EPT 与嵌套执行 | 仅向上提供 [公共接口](../include/hv/)，经 `host_ops` 调用宿主服务。物理 PCI 操作留在 [内核 PCI 服务](../krnl/devices/pci/) |
| [内核](krnl/README.md) | 物理页、页表、CPU、设备与宿主回调 | [AP 上线](../krnl/cpu/ap.cpp) 与 [VMX 会话获取](../krnl/hv_host_lifetime.hpp) 分开。[通用 worker](../krnl/cpu/workers.cpp) 执行跨核请求。[PCI 模块](../krnl/devices/pci/) 管理物理配置、中断和 DMA 撤销 |

硬件资源按 [HV 生命周期](hvpp/hv-classes.md) 回收。来宾可见行为和 I/O 提交规则见 [VM 与设备](hvpp/vm-design.md)。

## 二、运行时有哪些参与者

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
                               内核 Guest 控制状态机 → VMM / Machine → VM / HV
                                                                        │
                                                            vCPU 执行、内存与设备
                                                                        ▼
                                                               Guest OVMF → Guest OS
```

图中有两次固件启动。外层 UEFI 加载 Syle，内层 OVMF 运行在 Syle 管理的虚拟机中，从来宾可见的磁盘引导操作系统。Ring 3 管理程序属于 Syle，负责接收操作、持有 Guest 句柄和驱动生命周期。真机启动时，外层机器和固件由硬件提供。另有一条独立的 [host/](../host/) 路径，在已有 Linux 或 Windows 中加载驱动，共用 VMX 生命周期自检代码；当前开发脚本启动 Guest 走上图的 EFI 路径。

## 三、从启动追到一次 Guest 执行

| 阅读顺序 | 源码入口 | 重点看什么 |
| --- | --- | --- |
| 1. 固件交接 | [EFI 入口](../efi/src/main.c)、[启动菜单](../efi/src/menu.c)、[boot 策略](../boot/boot.c)、[交接结构](../include/syle/boot.h) | EFI 侧提供文件、内存和固件协议，boot 层处理配置与启动选择。内核通过 boot info 接收内存图、映像范围、帧缓冲和 ACPI 等数据。当前内核入口识别 V4。 |
| 2. 内核接管 | [汇编入口](../krnl/boot/entry.S)、[x86-64 异常初始化](../krnl/arch/x86_64/exceptions.c)、[syle_main](../krnl/boot/main.cpp) | 校验交接数据，初始化物理页分配器和页表。managed 固件配置还会绑定磁盘映像，按配置绑定显示，注册 Guest 后端，最后进入 Ring 3。 |
| 3. 创建与驱动 Guest | [交互管理程序](../user/mgmt/firmware_manual.c)、[公共 ABI](../include/syle/guest_control.h) | 从菜单的 create 开始跟踪句柄。start 后，管理循环反复发出 STEP，同时处理控制台。暂停、继续和销毁都通过这个边界。 |
| 4. 校验并分发请求 | [Ring 3 分发](../krnl/user/ring3.cpp)、[控制状态机](../hvpp/vm/guest_control.cpp)、[VMM 入口](../hvpp/vmm.hpp) | 对照 START 和 STEP 的前置状态，再看 owner 退出时的资源释放。这里区分管理请求的合法性与底层执行机制。 |
| 5. 跟进后端 | [注册和生命周期实现](../krnl/hv_host_mach.cpp)、[Machine 入口](../hvpp/mach/umach.hpp)、[VM 入口](../hvpp/vm/vm.hpp) | 从 `umach_prepare` 和 `umach` 追入装配与运行循环，再沿具体回调追踪 vCPU、内存与设备执行。 |

EFI 加载器与 boot 层通过 [boot_loader.h](../include/syle/boot_loader.h) 协作。EFI 提供文件读取、内存分配和退出固件的回调；boot 层负责限长读取、ELF 校验装载以及最终内存图的重试与清理。内核接收的数据布局由 [boot.h](../include/syle/boot.h) 定义。

## 四、按问题进入子系统

| 设计问题 | 源码落点 | 阅读边界 |
| --- | --- | --- |
| 内存由谁管理？ | [内核物理内存](../krnl/mem/memory.cpp)、[内核页表](../krnl/paging/paging.cpp)、[VM 地址空间](../hvpp/vm/vmem/vmem.hpp)、[固件内存适配](../krnl/hv_host_mem.cpp) | 先区分 Syle 自身的地址空间、Guest 可见的物理布局和设备窗口，再追映射关系。 |
| Guest 的磁盘请求落到哪里？ | [虚拟设备回调](../krnl/hv_host_devs.cpp)、[宿主存储](../krnl/devices/virtio_blk/)、[运行器](../m2/run.py) | 从 Guest 可见的块设备追到后端，再对照运行器传入的 seed、可写盘和快照参数。 |
| 多核和嵌套在哪里接入？ | [宿主并行执行](../krnl/hv_host_smp.cpp)、[AP 启动](../krnl/cpu/ap.cpp)、[嵌套 VMX 模型](../hvpp/hv/vmx/nested/nested_vmx.cpp)、[嵌套 EPT](../hvpp/hv/vmx/nested/nested_ept.cpp) | 先在构建器确认 host-parallel、vCPU 数量和 nested 的组合，再读相应实现。宿主 CPU、普通 Guest vCPU 和嵌套 Guest 属于不同执行层级。 |
| Windows 配置在哪里改变虚拟硬件？ | [UEFI 运行时配置](../cmake/uefi_runtime.cmake)、[构建器](../m2/build.py)、[宿主平台装配](../krnl/hv_host_mach.cpp) | 构建阶段选择内存、CPU 数和编译宏，运行时装配 ACPI 数据；生产 `hvpp/` 保持 Guest OS 无关，仅接收显式配置。 |

## 五、如何还原实际构建

1. [dev.sh](../dev.sh) 默认选择已有 Windows 构建目录并交给运行器。指定 `--rebuild` 或 `--debug` 时，脚本调用 M2 构建器生成新镜像。阅读某次运行前先确认镜像来源，已有镜像可能早于工作树修改。
2. [m2/build.py](../m2/build.py) 把 efi、boot、krnl、hv、hvpp、include、user 复制到输出目录的 source 树，再将本地 `m2/platform/` 合并到这棵树。同路径文件以覆盖后的内容参与构建。CMake 直接编译 firmware_manual.c 作为交互管理程序。
3. [顶层 CMake 工程](../CMakeLists.txt) 引入 [EFI 子工程](../efi/CMakeLists.txt)，后者定义启动器、内核和管理程序。[HV 源码清单](../hvpp/CMakeLists.txt) 和 [UEFI 运行时清单](../cmake/uefi_runtime.cmake) 列出实际链接的源文件、按文件启用的宏和可选配置。构建器通过 CMake 缓存传入选项，由 Ninja 在 source/efi/build 中生成产物。当前诊断目标由 [EFI 测试清单](../cmake/efi_tests.cmake) 注册，冻结快照中的旧命令仅供历史追溯。

## 六、评审时优先看的边界

- **四层依赖方向。** 核对 VM 是否只依赖公开 HV 接口、HV 是否独立于 VM 和内核私有实现，避免把平台/板级布局塞进 `VM` 或把 `VM` 状态回传给 `HV`。
- **控制状态与硬件资源。** 把控制状态机的 create、start、stop、release 与后端相应回调并排阅读，逐项核对谁持有 vCPU、映射和设备，以及准备中途失败或管理程序退出时由谁释放。
- **固件执行与设备模型。** 评估拆分时先沿一个具体事件追踪状态读写，例如一次块设备请求或一次 APIC 定时器中断，再判断哪些状态应随设备、vCPU 或整台 VM 存活。

查验行为时，[krnl/tests](../krnl/tests/) 提供模块级用例，[efi/tests](../efi/tests/) 覆盖启动和镜像场景，[hv/tests](../hv/tests/) 提供契约测试，[M2 验收记录](m2/README.md) 按配置描述运行结果。

## 宿主驱动与 EFI 的区别

[宿主模块](../host/)在已有 Linux 或 Windows 上检查单核 VMX 生命周期。管理员启动自检后，模块依次执行 VMXON、VMCS 加载与核对、VMCLEAR 和 VMXOFF。失败时必须先确认硬件不再引用资源才能释放页。该路径不启动来宾。Linux 构建入口为 `cmake --build build/host-tests --target linux_host`，需要匹配运行内核的构建头文件。

内核链接的 C++20 对象使用固定容量池和稳定地址。关闭异常、RTTI 和线程安全局部静态初始化，避免堆依赖和全局构造。用 `sh hv/tests/arch_closure.sh` 核对编译依赖及 freestanding 约束。
