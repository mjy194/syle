# Syle boot 层

`boot` 是启动策略层，不依赖 EFI 类型，不是用户态运行时菜单。EFI adapter
通过 `include/syle/boot_platform.h` 提供临时的平台操作，boot 解析配置后调用 EFI 菜单选择条目，校验返回的索引，再通过 `launch` 完成资源准备与内核交接。
当前构建将启动策略链接进 EFI 加载器，内核单独生成 ELF。

平台接口只能在 firmware Boot Services 仍有效期间调用，不能保存在交接给
内核的 `boot_info` 中。`launch` 成功后不返回；ExitBootServices 后也不得
返回 boot、再次调用输入/延迟/文件读取等 firmware 操作。

## EFI 与内核的启动协议

当前 x86-64 协议为 V4。加载器和内核共享 [syle_boot_info 的 C 布局](../include/syle/boot.h)。菜单和文件操作属于加载阶段，内核从以下边界接管机器。

1. 加载器装载所选 ELF 的各段，记录入口和内存范围。当前内核要求装载基址为 `0x04000000`，入口位于内核镜像范围内。
2. 加载器获取最终内存映射，随即用镜像句柄和最新的 `MapKey` 调用 `ExitBootServices`。键过期时重新获取映射，退出最多尝试三次。首次尝试退出后若最终失败，加载器停机。此过程只依赖固件操作，`MapKey` 留在加载器内。[退出事务](firmware_io.c)
3. 退出成功后，加载器关闭可屏蔽中断，写入最终映射并置 `boot_services_exited = 1`，按 x86-64 System V 调用约定执行 `entry(&boot)`。`RDI` 指向可读的交接记录，入口不返回。[EFI 交接](../efi/src/main.c)
4. 内核入口暂用继承的页表，切换到内核镜像内的启动栈，再调用 `kernel_runtime`。内核安装早期异常处理并校验记录，校验失败时触发 `INVALID BOOT INFO`。[入口汇编](../krnl/boot/entry.S) · [运行时](../krnl/io/runtime.c)

| 交接内容 | 内核如何解释 |
|---|---|
| 内存映射 | 从 `memory_map` 开始，按 `descriptor_size` 步进，读取 `memory_map_bytes` 个有效字节。`map_buffer` 描述整块保留容量。 |
| 镜像与载荷 | `image` 包含加载器及静态交接记录，`kernel_image` 是独立内核分配。`user_image` 是可选载荷的有效范围，`user_image_buffer` 是其完整分配。SMP 配置还可提供低地址跳板页。 |
| 平台与策略 | framebuffer、UART 和 ACPI 字段描述固件发现的平台资源。显示参数单独校验。Syle 通过 `mode`、`host_cpus` 和 `restart_host` 接收启动选项。尾部可选字段供固件崩溃记录使用。 |

交接地址按物理地址恒等映射。加载器保证记录及其引用的数据在交接时可读。`inherited_rsp` 和 `inherited_cr3` 是交接前的快照。V4 约定 `inherited_stack_and_tables = 1`、`reclaim_allowed = 0`，内核更换栈和页表后仍须保留继承的固件分配。

加载器写入 `SYLE_BOOT_MAGIC`、版本 4 和完整结构大小。校验器也接受截至 `offsetof(struct syle_boot_info, crash_set_variable)` 的旧 V4 前缀长度。当前运行时按完整结构复制，因此即使声明旧长度，底层存储仍须提供完整结构大小的可读空间。[校验规则](../include/syle/boot_validate.h) · [运行时复制](../krnl/io/runtime.c)

## 配置

[配置解析器](config.c) 读取启动配置。[启动菜单](../efi/src/menu.c) 展示选项、处理按键并返回所选条目的索引。[启动流程](boot.c) 校验索引后交给平台加载对应镜像。

基础镜像从 [boot.cfg](boot.cfg) 复制配置到 ESP 的 `/syle/boot.cfg`。M2 运行器使用[同格式的配置](../m2/boot.cfg)，默认超时为 0 秒。基础配置如下。

```ini
default=normal
timeout=3
title=Syle
```

全局设置写在第一个条目之前。每个 `[entry ID]` 增加一个菜单项，按文件顺序编号 1–9。全局 `title` 是菜单标题；条目的 `title` 是用户看到的选项名称。`default` 引用条目 ID，省略时选第一项。ID 可使用小写字母、数字、下划线和短横线，最长 31 字符。

```ini
title=Syle boot menu
timeout=5
default=stable

[entry stable]
title=Start stable kernel
kernel=/syle/krnl.elf
payload=/syle/mgmt.elf

[entry previous]
title=Start previous kernel
kernel=/previous/krnl.elf
payload=/previous/mgmt.elf

[entry check]
title=Run diagnostics
kernel=/syle/krnl.elf
mode=diagnostic
```

每项必须有 `title` 和 `kernel`。`mode` 默认为 `normal`。镜像路径以启动 ESP 根目录为起点，用 `/` 分隔，最长 127 个可打印 ASCII 字符，不接受空路径段、`.` 或 `..`。将所选文件部署到 ESP 上对应位置；所有内核必须符合 Syle 的 ELF 和启动交接约定。普通镜像中 `payload` 是管理程序，默认 `/syle/mgmt.elf`；M2 中它是启动磁盘，默认 `/syle/disk.img`。基础内核的诊断模式仅加载内核。旧的无条目配置仍使用内置的 normal 和 diagnostic 两项。

并行 Windows 镜像默认使用 `host_cpus=auto` 和 `restart=guest`。前者将本次启动可用的逻辑 CPU 提供给 Windows（最多 128 个），也可填 1–128 限制数量。后者让 Windows 的重启请求只重置来宾。需要整机重启时，在 ESP 的 `/syle/boot.cfg` 里设置 `restart=host`，下次启动生效。

- 最多 4096 字节，ASCII 文本，允许 LF/CRLF、空行、行首 `#` 注释、键值两侧空白。
- 自定义条目中的 ID 必须唯一，全局 `default` 必须匹配已有 ID。
- `timeout`：0–30 秒；0 立即启动，不等待按键。
- `title`：1–80 个可打印 ASCII 字符。
- 字段可省略；重复/未知字段、非法值、NUL、超长文本一律拒绝，不部分应用。
- 文件不存在：默认 normal、3 秒、Syle。
- 读取错误或无效配置：明确打印错误，采用 diagnostic、0 秒，不启动管理程序。
  这是第一阶段的安全降级，不等同于配置成功。

菜单支持数字键选择对应条目，Enter 选择配置默认项。
在超时后自动选默认项；输入接口不可用时立即使用默认项。延迟采用平台提供的
100 ms 有界轮询，不需要 boot 自己实现中断或时钟驱动。模式选择不会表示
VMX、Windows 或其他 guest 已实现。

## Host 验证

```sh
boot/tests/policy.sh
```

覆盖配置正/负路径、全有或全无的解析、超时、数字选择、Enter、无输入、缺失/坏
配置、超大回调结果、launch 失败；ASan 与 UBSan 开启。LSan 在当前 ptrace
执行环境无法运行，因此关闭；本模块不动态分配内存。EFI/QEMU 端到端测试由
`efi` 层负责，host 测试本身不证明固件集成成功。

集成说明：正常镜像严格服从选择。`smoke`、`ud`、`pf`、`ring3-*` 是专用
测试镜像，编译时测试目标优先于菜单/配置，启动日志会明确打印
`BOOT.TEST_IMAGE_OVERRIDE`；不要把这些镜像当正常启动配置使用。

独立内核加载已接入：`kernel_elf.c` 在 boot 层负责严格 ELF 校验/清零/复制；
EFI 适配负责读 `syle/krnl.elf` 和向固件申请确切物理页。完成加载并取得最终
memory map 后执行 EBS，跳到 ELF 声明并校验过的入口。见 [KERNEL_ELF.md](KERNEL_ELF.md)。
