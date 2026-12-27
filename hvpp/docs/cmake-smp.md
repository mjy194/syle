# SMP 实验的 CMake 迁移

## 迁移前核对

基线为 `36bff829` 后的 CPU 模块拆分工作树。核对原实验目标、入口宏、宿主模型和 QEMU 脚本后，保留以下边界。

| 原目标 | 源文件归属 | 处理 |
|---|---|---|
| `smp`、`smp-ipi` | `krnl/tests/smp_probe.cpp` 和 `krnl/cpu/` 的物理 CPU 服务 | 单独构建两核配置，N19 启用 `SMP_IPI_TEST` |
| `smp-vmx` | `experiments/smp/` 的 C 探针、ACPI、VMX 和缓存适配，内核 AP 启动及 MTRR 实现 | 保留 VMX 能力拒绝路径 |
| `smp-guest`、`smp-shootdown`、`smp-controller`、`smp-kick` | 上述 VMX 入口加来宾、EPT 和汇编，后两项增加 `shootdown.c` | 保留 N21–N24 各自的编译开关和验收标记 |
| `smp-ept-test` | `krnl/tests/smp_ept.cpp` 和实验 EPT、缓存适配、来宾汇编 | 宿主 ASan/UBSan 测试，不执行 VMX |
| `cache-uc` | 缺少 `hv/cache_page.c`、`hv/experiments/cache/cache_uc_probe.c` | N26 退役 |
| `smp-maintenance`、`smp-cache-transition` | 缺少 `hv/cache_rendezvous.c` 等缓存实现 | N31A、N31B 退役 |

全部镜像使用独立 CMake 构建目录。旧的 `efi/build`、对象名及依赖文件均不参与生成。历史脚本以退出码 77 报告跳过。

## 入口和验证

启用 `SYLE_EFI_TESTS` 后，构建 `efi_smp`、`efi_smp-ipi`、`efi_smp-vmx`、`efi_smp-guest`、`efi_smp-shootdown`、`efi_smp-controller` 或 `efi_smp-kick`。每个目标在构建目录内生成各自的 `<name>-esp`。运行 `bash efi/tests/smp.sh` 等脚本时，`SYLE_BUILD_DIR` 可指定已有的 Ninja 构建目录。`smp-bootstrap-test` 和 `smp-ept-test` 分别编译并运行宿主模型。

- 七个镜像均完成构建，第二次构建无待执行步骤。将 `build/k-smp-acpi.d` 手工设为依赖已删除的 `../krnl/cpu/smp_acpi.c` 后，`efi_smp-vmx` 仍可全量和增量构建。
- 启动页和 EPT 宿主模型通过 ASan、UBSan。七个驱动都通过双核 TCG 测试，N18 验证 INIT/SIPI 与邮箱，N19 验证 IPI 和 EOI，N20–N24 仅验证无 VMX 时拒绝执行的路径。未验证 KVM 或物理硬件上的 VMX 操作。
