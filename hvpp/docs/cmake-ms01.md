# MS-01 构建迁移核对

基线 `36bff829`。以下路径保留原有测试归属，不移动历史场景或证据文件。

| 路径 | 现有职责 | 迁移范围 |
|---|---|---|
| `ms01/run.py` | 顺序构建、分组执行与证据归档 | 通过通用 EFI 测试构建脚本生成普通、Smoke、Faults 和 Ring3 镜像，按实际路径传递内核 ELF 并跟踪 CMake 输入 |
| `ms01/runtime_fingerprint.py` 和 `ms01/tests/` | 工具版本与聚合契约 | 记录 CMake、Ninja，检查目标列表和构建目录 |
| `efi/tests/ms01_*.py` | 调试器、CPU 边界、异常与 EFI 失败注入 | 复制独立的 ESP 和对应符号，沿用锁、构建超时和镜像哈希检查 |
| `ms01/README.md`、`ms01/DIAGNOSTICS.md` | 运行说明 | 说明默认和自定义构建目录 |
| `boot/tests/kernel_elf.sh`、`efi/tests/firmware_diagnostics.sh` | 宿主 ELF 加载检查 | 传入实际镜像时使用普通 EFI loader 的 64 MiB 上限，无镜像时保留 8 MiB 默认边界测试 |

## 本地验证

- 独立目录构建 `image`、`efi_smoke`、`efi_faults`、`efi_ring3`，再次构建普通镜像时 Ninja 无待执行任务。核对快照中的内核和启动器符号与原始文件逐字节一致。
- `python3 ms01/run.py --group host` 在自定义 `SYLE_BUILD_DIR` 下通过全部 17 项，运行期间源码哈希无变化。额外运行无参数的 `sh boot/tests/kernel_elf.sh` 也通过。两种上限均验证恰好到界时加载成功、超出一字节时拒绝。当前普通镜像装载跨度为 21.375 MiB。
- 对象检查先预处理汇编，避免把调试和普通 INT3 分支同时汇编。静态检查只在普通入口中匹配 panic 调用，保留缺失调用等负例。
- TCG/OVMF 下通过 `ms01_debugger.py` 和 `ms01_fallback_vectors.py --vectors 32,127,128,254,255`。批处理 GDB 禁用个人初始化脚本，防止调试插件干扰重连。该抽测不覆盖全部 224 个向量、其他运行时套件或物理硬件。
