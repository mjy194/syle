# HV 宿主测试

本目录保存架构与设备模型、正式运行器片段及生命周期的宿主验证。测试通过不等于实际 VM-entry、INVEPT、DMA 或 Guest 启动已验证。

从仓库根目录执行统一入口：

```sh
EFI_PREFIX=/path/to/gnu-efi-prefix bash krnl/tests/linux_host_contracts.sh
```

多数局部测试有对应 `.sh`，例如 `sh hv/tests/hpet_commit.sh`。部分历史审查仍由 `efi/tests` 组织：

- `typed_root_overlap_test.c`：`efi/tests/nested39b2.sh` 的协议测试。
- `typed_root_atomic_entry_review_test.c`、`nested_atomic_dispatch_review_test.c`、`nested_atomic_fixture_review_test.c`、`nested_owner_atomic_review_test.c`：`efi/tests/nested41c_independent_review.py` 的四个生产切片。

完整 N41C 审查还运行削弱约束的变异测试，要求变异代码先编译成功，再触发语义断言，并检查源码哈希未变。它不同于只运行四个基础切片。

部分共享测试 fixture 仍位于 `hv/`、`krnl/tests` 和 `efi/tests`，由多组历史审查复用。继续迁移时必须同步所有入口和临时变异源码的包含路径，不应将 fixture 计入正式 HV 源集。

平台控制可分别执行 `sh hv/tests/platform_control.sh`（独立模型）与 `sh hv/tests/platform_control_owner.sh`（正式运行器适配，普通/BOOT_PERF 两种配置），检查提交顺序、部分失败、同步重入和 VM 隔离。
