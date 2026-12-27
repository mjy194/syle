# Syle 宿主模块（L0 生命周期自检）

这是一组可加载的 Linux/Windows 宿主适配模块，共用 `common/vmx_session.c`。
它们直接执行物理 VMX 指令，拒绝 CPUID 报告已有 Hypervisor 的环境。
Linux 不经过 `/dev/kvm`；Windows 不使用 WHPX/Hyper-V。

**当前完成范围是 VMX 生命周期自检，不是可以启动 Windows/Linux Guest 的完整虚拟机驱动。**
尚未接入 VMLAUNCH、VM Exit 处理、EPT、来宾内存、调度或设备直通；现有 EFI
启动的 Syle 不受此模块影响。裸机后端仍独立，后续需要继续抽取共用运行核心。

## 行为与生命周期

加载只注册控制设备。管理员显式调用 `cycle` 后，在一个固定 CPU 上同步执行：

```
检查 Intel VMX、外层 Hypervisor、固件策略、CR0/CR4、VMX 内存要求
→ 设置 CR4.VMXE → VMXON → VMCLEAR → VMPTRLD → VMPTRST 核对
→ VMCLEAR → VMXOFF → 恢复原 CR4 → 释放两页内存
```

整个 VMX 事务不迁移、不调度，并保持本地中断关闭；返回用户态前已完成清理。
Linux 使用 CPU hotplug 读锁和同步目标 CPU 回调；Windows 使用处理器组亲和性，
提升 IRQL 并暂时关闭中断。每个平台串行化自检请求。失败记录具体步骤，VMXON
失败不执行 VMXOFF；成功进入后的后续失败必须先 VMXOFF，再恢复 CR4、释放页。
VMXOFF 如果失败则 fail-stop，禁止带着仍被硬件引用的内存继续卸载。

不修改 IA32_FEATURE_CONTROL，不关闭系统安全配置，不接管 IOMMU，不使用用户提供
的物理地址。设备接口仅允许管理员使用（Linux 0600 + CAP_SYS_ADMIN；Windows
SYSTEM/Administrators ACL + 读写 IOCTL）。没有驻留的 Guest 或异步模块回调。
模块强制卸载不受支持。

## Linux

需要对应当前运行内核的完整构建头文件、x86-64 Intel CPU。CMake 编译控制程序，并在构建目录中调用 Linux 自带的 Kbuild 生成模块。只有模块目标需要 GNU Make。交叉版本构建可用 `-DKDIR=...` 指定内核构建树。

```sh
cmake --preset host-tests
cmake --build build/host-tests --target linux_host
```

在真实 Linux 宿主的终端中运行。先正常关闭 KVM 虚拟机，避免虚拟机管理服务
重新启动虚拟机，然后释放 KVM 对 VT-x 的占用：

```sh
sudo modprobe -r kvm_intel kvm
sudo insmod build/host-tests/host/linux/syle_host.ko
sudo build/host-tests/host/linux/syle-hostctl cycle
sudo rmmod syle_host
sudo modprobe kvm_intel
```

不要强制卸载正在使用的 KVM。模块检查目标 CPU 的 CR4.VMXE，已占用就拒绝；
这不是与 KVM/其他 VMM 共享 CPU 所有权的协议。开发测试期间应独占使用。
Secure Boot/内核签名策略可能要求先按宿主自己的流程签名 `.ko`。

返回 `abi=1 ... step=7 error=0` 表示整个生命周期完成。重复执行 `cycle` 可以检查
硬件生命周期可重复性，但不代表已验证 Guest 执行。

## Linux PCI 只读发现

加载模块后执行：

```sh
sudo build/host-tests/host/linux/syle-hostctl pci
```

此命令通过 Linux PCI 子系统返回 BDF、ID、class、父桥与 MSI/MSI-X/PCIe 能力。
不启用 VT-x、不改变设备归属，**仅查询 PCI 时无需卸载 KVM**。清单最多 128 项，
超出时显示实际总数与截断标志，并返回非零退出码。完整过程见
[PCI 发现说明](../docs/pci-default-assignment.md)。Windows 尚未接入此查询。

## Windows

目标为 Intel x64 Windows，Visual Studio 2022 C++ 工具链与配套 WDK。
在配置好 WDK 的构建终端中：

```bat
msbuild host\windows\syle_host.vcxproj /p:Configuration=Release /p:Platform=x64
cl /W4 /WX host\windows\ctl.c /Fe:syle-hostctl.exe
```

项目使用 WDM、MASM 和 `Wdmsec.lib`。构建默认不签名，加载前必须按目标系统
驱动签名策略签名。不要把 Linux 下的交叉编译检查当成 WDK 构建或驱动认证。

当 Hyper-V/VBS 已经作为 L0 运行时，本驱动返回 `SYLE_HYPERVISOR_PRESENT`
（数值 2），不会尝试夺取 VT-x。若需要直接 L0 测试，必须预先准备没有外层
Hypervisor 的测试系统；驱动不会自动修改 Windows 的启动和安全设置。

在管理员终端中，用实际已签名 `.sys` 的绝对路径安装临时测试服务：

```bat
sc.exe create SyleHost type= kernel start= demand binPath= "C:\syle\syle_host.sys"
sc.exe start SyleHost
syle-hostctl.exe cycle
sc.exe stop SyleHost
sc.exe delete SyleHost
```

控制程序退出后即可停止服务；每次 IOCTL 返回前 VMX 已退出。没有把正在运行的
Windows 转换为 Guest，也没有替换 Windows 的调度或驱动体系。

## 诊断

`step`：1 准入检查，2 VMXON，3 初始 VMCLEAR，4 VMPTRLD，5 VMPTRST，
6 释放 VMCLEAR，7 完成。`instruction_status` 为 VMX 指令失败标志（非零），
**不是** VM-instruction error 字段的错误号。

`error` 定义位于 `common/vmx_session.h`：常见 2=外层 Hypervisor，
3=固件未锁定 FEATURE_CONTROL，4=固件禁用 VMX，6=VMXE 已占用，
10=指令失败。`cpu` 在 Windows 编码为 `group << 16 | number`。

## 已完成验证与剩余工作

- `sh host/tests/run.sh`：ASan/UBSan 下测试准入、每个 VMX 操作失败、VMCS 核对
  失败、CR4 恢复、清理顺序和 1000 次模拟周期。
- Linux 模块已针对当前 7.3.6-arch1-1 内核构建，控制程序编译通过。
- Windows 驱动 C 源码用 MinGW DDK 头文件交叉编译通过，MASM 源码用 llvm-ml
  汇编通过，控制程序交叉编译通过。尚未在微软 WDK 中链接、签名和运行。
- 尚未在真实内核加载任一模块，未执行物理 VMX 自检。

下一阶段需要最小 Guest 的 VMLAUNCH/VM Exit 闭环，然后再接入 EPT、Guest
配置和多 vCPU 调度。内核模块故障可能导致整台宿主崩溃，因此首次硬件测试应在
可恢复的测试机器上进行。

API 参考：
[Microsoft VMX intrinsics](https://learn.microsoft.com/en-us/cpp/intrinsics/vmx-on?view=msvc-170)、
[Windows 设备 ACL](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/sddl-for-device-objects)、
[Windows 处理器组亲和性恢复](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kereverttousergroupaffinitythread)。
