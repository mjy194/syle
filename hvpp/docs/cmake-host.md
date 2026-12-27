# 宿主验证迁移核对

基线为 `36bff829` 加当前 CPU 迁移工作树。保留原有宿主验证范围，单独配置时不构建 EFI，也不需要 OVMF。

| 原位置 | 已核对的职责 | 迁移决定 |
|---|---|---|
| `krnl/tests/linux_host_contracts.sh` | 逐项运行 HV、VM、内核、SMP 模型、启动、管理和来宾工具测试 | 清单移到 `cmake/host_tests.cmake`，原脚本只负责独立配置与调用 CTest |
| `hvpp/tests/cpu_pool.cpp`、`krnl/tests/virtio_irq.cpp` | 聚合脚本内联编译 C++20，启用 ASan、UBSan 及不可恢复诊断 | 使用独立 Ninja 目标，输出放在构建目录 |
| `krnl/tests/linux_uart.c`、`hvpp/vm/devices/uart/model.cpp` | C11 调用 freestanding C++20，使用 C 链接器验证 ABI | 保留 C 链接与运行库约束 |
| `CMakePresets.json` | 四个 EFI 配置 | 增加仅宿主配置，补齐构建和测试预设 |

已有独立脚本保留各自的临时构建目录。`guest/linux-baseline/test.sh` 使用固定 `/tmp/syle-program-test`，须避免与同类用例同时运行。原清单未包括在源码树写入 `krnl/tests/build` 的独立分页测试。

## 使用方式

```sh
cmake --preset host-tests
cmake --build --preset host-tests
ctest --preset host-tests -j 5
ctest --preset host-tests -L '^cpu$'
sh krnl/tests/linux_host_contracts.sh -L '^vm$'
```

宿主清单含 44 项测试和 1 项按需编译步骤。`host.build` 是 CTest fixture，在需要 CPU 池、virtio IRQ 或 UART 测试时只构建一次。其余脚本保留原编译方法。普通 EFI 镜像构建默认不编译这些宿主程序。各测试标记 `host`，按 `architecture`、`hv`、`vm`、`vmm`、`kernel`、`cpu`、`memory`、`device`、`boot`、`abi`、`management`、`guest`、`nested`、`experiment` 等标签筛选。使用锚点区分 `vm` 和 `vmm`。

`efi-tests` 预设构建 `efi_tests`，仅运行标记 `efi` 的用例。四个生产预设均有同名 build 和 test 预设。预设文件使用版本 3，要求 CMake 3.21 或更高。

## 验证

本地 Linux 以 5 路并发运行宿主套件，45 项通过。旧脚本在独立临时构建目录运行三个原内联用例及构建 fixture，4 项通过。核对 UART 最终链接命令使用 `cc`，未隐式添加 `libstdc++`。CTest 资源锁只覆盖同一次运行，独立启动的多个套件仍会共享来宾基线程序的固定临时文件名。此处仅记录宿主软件证据。
