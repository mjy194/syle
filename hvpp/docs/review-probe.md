# R3 固定拓扑探针

## 修改前核对

| 文件 | 现有职责 | 修改边界 |
|---|---|---|
| `cmake/uefi_runtime.cmake` | 探针宏仅用于 Host Glue，加载器默认自动发现核数 | 为探针明确指定两个宿主核，将标记传给 EFI 和内核启动入口 |
| `include/syle/runtime_profile.h`、`efi/src/main.c` | 校验通用格式，允许 ESP 覆盖默认值 | 明确区分通用格式与镜像能力，在发布配置和预留额外磁盘前拒绝不兼容记录 |
| `krnl/boot/main.cpp`、`krnl/hv_host_mach.cpp` | 检查启动信息、注册槽位并启动宿主核 | 重新检查交接的拓扑和镜像能力，保持探针固定的单机入口 |
| `boot/tests/second_disk.sh` | 验证磁盘和运行时配置 | 追加普通和探针构建下的 C11、C++20 配置测试 |

探针只接受 `0 2 1 0 0` 对应的拓扑。宿主核数 0 代表自动发现，不能保证固定为 2，因此不接受该覆盖。没有显式配置时由探针加载器提供固定默认值。普通镜像仍支持原有菜单和自动发现。

注册时尚未启动 AP。CREATE 阶段通过 `syle_runtime_width` 读取实际在线核数，探针只接受两个在线宿主核，且请求宽度必须为 0（使用默认值）或 1。普通单机允许超订至 128 个 vCPU，多机每个来宾的宽度不得超过在线核数。

GCC 与 Clang 均通过 `sh boot/tests/second_disk.sh` 的 C11 和 C++20 ASan/UBSan 检查，覆盖非法 ESP 记录 `3 2 1 1 0`、拒绝时输出不变、槽位越界及 CREATE 宽度。`--nested --domain-probe` 镜像构建通过，Ninja 命令确认三个入口均启用探针标记。
