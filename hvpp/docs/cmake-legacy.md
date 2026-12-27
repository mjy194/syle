# EFI 历史 VMX 与 Nested 诊断核对

以 `36bff829` 和 CPU 迁移工作树为准。退役入口只向标准错误说明原因并以 77 退出，不编译、创建目录或启动虚拟机。77 表示跳过，不能计入通过数。旧规则和历史断言可通过 `git show 36bff829:efi/tests/nested41c.sh` 等命令查阅。该提交用于追溯脚本，重现实验仍需匹配当时的 HV 源码。

|入口|已核对的依赖|处理|
|---|---|---|
|`efi/tests/vmx.sh`|根模式只需要 `hvpp/hv/vmx/vmx_probe.cpp` 的 `VMX_ROOT_TEST` 变体和现有策略测试|迁移到 `efi_vmx`，继续检查 TCG 不支持 VMX 时的输出|
|`vmx-guest`、EPT、事件、中断与单核 Nested 诊断|旧 `hv/vmx_guest.c`、`hv/ept.c`、`hv/nested_guest.c` 等已移除|退役旧镜像脚本|
|`smp-nested` 系列和依赖旧配置的 Python 验收|旧 `hv/nested_parallel.c`、`hv/nested_guest.c`、`hv/typed_root_overlap.c` 等已移除|退役旧镜像、编译参数提取和关联源码断言入口|
|`nested41c_integration.py`、`nested41c_independent_review.py`、`nested47b_wiring.py`|依赖旧 Nested 实现，迁移 SMP 驱动路径无法恢复整套验证|移除不可达的动态路径查找和源码断言，仅保留跳过入口|

这里的退役仅涉及早期 EFI 实验。现行 VMX 后端、Nested 生命周期测试以及 M4、M6 的 KVM 验收继续独立运行。

## 验证范围

逐个验证了 66 个旧镜像 Shell 入口和 18 个关联 Python 入口，均以 77 退出，标准输出为空，标准错误只报告跳过。另有 N26、N31A 和 N31B 三个已退役的缓存诊断入口遵循相同约定。独立运行的模型和源码分析工具保留各自入口。

在独立 Ninja 构建目录执行 `bash efi/tests/vmx.sh`，通过 ASan/UBSan 策略测试与 TCG 的 `CPUID.VMX=0` 分支。此处未在物理硬件上执行 VMX 指令。
