# CMake 构建统一

基线 `36bff829` 和当前 CPU 文件迁移工作树。修改前已核对以下归属。

|原入口|当前用途|迁移范围|
|---|---|---|
|根目录、`efi/CMakeLists.txt`、`cmake/`|正式固件、普通 ESP 和四个 Ninja 预设|共享 EFI 链接与镜像生成，隔离宿主和固件编译选项|
|`experiments/efi-make`、`efi/tests`、`experiments/smp`|独立诊断镜像及历史探针|按现存源码注册可用目标，移除旧依赖加载入口，退役已缺失实现的镜像|
|`krnl/tests/linux_host_contracts.sh`|宿主测试清单|由 CTest 管理，保留兼容入口|
|`ms01/`、`tests/virtio_ro/`、`tools/`|构建驱动、历史连接证明与输入哈希|更新可用入口及输入列表，区分历史证明|
|`host/linux`、来宾 Linux 构建|上游内核 Kbuild|保留外部内核工具链边界|

## 使用方式

在仓库根目录执行 `cmake --preset <名称>`，再运行 `cmake --build --preset <名称>` 和 `ctest --preset <名称>`。每个预设使用独立的 `build/<名称>` 目录。首次配置前按[项目说明](../../README.md#构建与运行)准备工具链和固件。运行时预设使用 M2 固件，诊断用的外层 OVMF 可由测试进程单独指定。

|入口|用途|
|---|---|
|`host-tests`|[宿主契约](cmake-host.md)，支持 `ctest --preset host-tests -L '^cpu$'` 等筛选|
|`efi-tests`|普通 ESP、24 个独立诊断 ESP、10 个实验 ELF 和 SMP EPT 宿主模型。`-L '^tcg$'` 选择整机检查，`-L '^elf$'` 选择独立负载检查，`-R '^efi.smp_ept$'` 选择 EPT 回归|
|`linux-default`、`linux-nested`、`windows-4vcpu-nested`、`runtime-smp-nested`|构建运行时镜像，CTest 运行宿主契约。启动来宾另见 [M2](../../m2/README.md)|

单独构建使用 `cmake --build build/efi-tests --target <目标>`。普通 `image` 输出到 `esp/`，各诊断输出到 `<名称>-esp/`。单独运行驱动时，`SYLE_BUILD_DIR` 可设为诊断构建目录的绝对路径。QEMU 使用只读 VirtIO ESP，每次复制变量模板。测试共享构建目录和 QMP 端口，CTest 会串行调度。

|原目标或用途|CMake 目标|
|---|---|
|普通 `all`、所有诊断|`image`、`efi_tests`|
|[基础诊断](cmake-base.md)|`efi_smoke`、`efi_faults`、`efi_ring3`、`efi_memory_checks`、`efi_wx_alias`、`efi_vmx`|
|[SMP 实验](cmake-smp.md)|`efi_smp`、`efi_smp-ipi`、`efi_smp-vmx`、`efi_smp-guest`、`efi_smp-shootdown`、`efi_smp-controller`、`efi_smp-kick`|
|[独立来宾和管理程序](cmake-guest.md)|`guest-payloads`、`simple-guest-payload`、`uart-guest-payload`、`mgmt-guest-*`|
|Linux 宿主模块和控制工具|`cmake --build build/host-tests --target linux_host`，模块由上游 Kbuild 生成|

[MS01](cmake-ms01.md) 与 [VirtIO 静态链接证明](cmake-proof.md) 各自保留证据采集流程。依赖已删除 HV 实现的[历史实验](cmake-legacy.md)退出 77，跳过项不计入通过数。原始 Make 清单可从 `36bff829` 查阅，独立的历史汇编保留在 `experiments/legacy/`。旧里程碑和 `experiments/m2-snapshots/` 记录当时的源码布局，复现需配套历史版本。

## 本地验证

- 结构与构建通过 `git diff --check`、架构闭包、最终 ELF 检查、四个运行时预设、普通双 OFF、嵌套调试、Linux 并行宿主及 M4 域探针快照。四个运行时预设和三个额外配置再次构建均无工作。
- 跨版本验证在隔离目录从 `36bff829` 建立普通 Ninja 树并用原规则生成 `k-smp-{acpi,cpu,vmx-local,guest}.d`。保留这四个文件与原 CMake 缓存，在相同源码路径换入迁移后的工作树，重新配置并构建 `efi_tests`。新图编译 `experiments/smp/smp_acpi.c`，二次构建无工作，无需清理旧依赖。
- 初次迁移验证通过宿主 CTest 45/45（含一次构建），EFI CTest 17/17（15 组 TCG 和两项 ELF 检查）。另通过 GDB 启动断点、MS01 宿主 17 项、5 个抽样异常向量和普通 VirtIO 静态链接证明。宿主消毒器默认关闭泄漏检测。
- 后续新增 `efi.smp_ept` 和 `efi.build_cache`。后者在独立目录测试错误前缀后的恢复、GNU-EFI 路径冲突、错误源码快照和禁用 EFI 的缓存。已完成配置的目录以缓存为准，切换工具链时指定新目录。MS01 记录的路径及文件哈希见[运行说明](../../ms01/README.md#run)。
- 硬件范围未验证。TCG 的 VMX 相关用例检查能力拒绝分支。Linux 模块仅构建，未加载。未运行物理 VT-x、嵌套 L2、VT-d、PCI 直通或 SVM。
