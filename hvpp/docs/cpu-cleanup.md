# 物理 CPU 模块归属核对

基线 `36bff829`。迁移前已核对 CMake 内核编译清单、实验 Make 依赖、宿主测试与头文件引用。

|原位置 `krnl/cpu/`|使用者与迁移决定|
|---|---|
|`cpu.cpp`、`cpu_topology.cpp`、`ap.cpp`、`ap_native.hpp`、`workers.cpp`|内核物理 CPU 服务及 N18/N19。拓扑实现改名为 `topology.cpp`，私有硬件接口改名为 `native.hpp`|
|`smp_cpu.cpp`、`smp_entry.S`、`smp_cpu.h`|AP 启动、异常和 IPI 实现改名为 `bootstrap.cpp` 和 `entry.S`。C++ 服务与 C 探针共用 `include/krnl/smp_cpu.h`，直接使用 `HOST_AP_LIMIT`|
|`smp.h`|仅供 `SMP_TEST` 内核入口及探针实现，归 `krnl/tests/`|
|`smp.c`、`smp_acpi.{c,h}`、`shootdown.{c,h}`、`smp_boot_platform.inc`、`smp_cache_transition.inc`|历史 SMP 诊断与独立 C 模型，迁入 `experiments/smp/`，生产拓扑由 C++ 服务提供|
|`smp_guest.{c,h}`、`smp_guest_entry.S`、`smp_vmx.{c,h}`、`smp_vmx_cache.cpp`、`smp_ept.{cpp,h}`、`smp_nested.inc`|仅实验构建，随诊断驱动迁入 `experiments/smp/`|

## 验证范围

- 普通生产内核 ELF 与基线逐字节一致。关闭 UEFI Runtime 和 M2 的镜像也已构建。
- `sh krnl/tests/host_smp_topology.sh` 检查 C++ 拓扑服务。`sh experiments/smp/test.sh` 单独验证旧 ACPI、VMX 策略、来宾退出与 shootdown 模型。两个入口均由 Linux 宿主回归调用。
- N18 和 N19 在双核 QEMU TCG 下通过。`smp-ept-test` 通过宿主测试。`smp-vmx`、`smp-guest`、`smp-shootdown`、`smp-controller`、`smp-kick` 仅验证镜像构建。
- 对照基线和迁移后的 Make 依赖，`smp-maintenance` 和 `smp-cache-transition` 都缺少 `hv/cache_rendezvous.c`，N47B 的 SMP 对象都缺少 `hv/nested_source_replace_runtime.inc`。保留历史入口，未恢复已退役的 HV 实现。
