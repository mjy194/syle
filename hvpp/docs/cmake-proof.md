# 只读 virtio 静态链接验证迁移

|归属|现状|处理|
|---|---|---|
|`tests/virtio_ro/final_link.sh`|读取实验构建的 `KCOMMON`，替换内存对象，链接普通入口与 `KRUNTIME`|在临时 Ninja 构建中复用诊断内核源码、核心和 VMX 能力探测对象，加入普通入口、Ring3、局部化 PMM 和 WB 发布|
|`tests/virtio_ro/final_link_check.py`、`capture_proof.py`|检查平铺对象目录、依赖文件和链接映射|以实际链接映射和 Ninja 依赖为准，保留最终 ELF、对象、源码、头文件及构建控制文件证据|
|`tests/virtio_ro/managed_final_link.sh`|历史 managed-host-clock-24 依赖已退役的 Linux Guest Manager|显式返回 77，跳过历史证明|

普通入口保持 8 MiB 窗口和 0x04000000 基址。该验证不启动内核，不运行原生 DMA。

验证命令为 `EFI_PREFIX="$PWD/efi/build/win11-queue-recheck/deps/usr" sh tests/virtio_ro/final_link.sh NEW_OUTPUT_DIRECTORY`。本次静态证明链接 31 个对象，内核占用 2,568,192 字节。ELF、符号局部化、重定位、无 LTO 与宿主 MFENCE 检查通过。单独使用 `EFI_INC`、含空格的输出路径及设置 `PYTHONOPTIMIZE=1` 也通过。已核实拒绝复用旧目录和注入普通 PMM 对象的链接映射，退役入口返回 77 且未创建输出目录。
