# 来宾实验构建归属核对

基线 `36bff829`。迁移前按原有实验规则的源码、链接脚本和测试入口逐项核对。保留可独立构建的 ELF，旧整机配置的缺失源码不从本地快照补入。

|原规则|已核对的依赖与状态|迁移决定|
|---|---|---|
|`simple-guest.mk`|`guest/simple/main.S` 和 `guest/uart/main.S` 共用 `guest/simple/link.ld`。整机依赖的 `hv/simple_guest.c`、`hv/guest_uart.c`、`hv/vmx_guest.S` 已缺失|保留两个来宾 ELF，退役整机 ESP|
|`managed-*.mk`|前端仍在 `user/mgmt`，内核依赖的 `hv/linux_guest_startup.c`、`hvpp/hv/native/host_fault.S` 或 `hvpp/hv/vmx/cpu_entry.S` 已缺失|保留独立的 Ring3 前端 ELF，退役旧内核及依赖它的组合目标|
|`linux-first-exit-recovery.mk`|首退出、CR、PF 和后续派生镜像共用已缺失的旧 VMX 入口及异常汇编，首退出还依赖 `hv/linux_first_exit_recovery.c`|退役旧整机目标，不引入旧固件或历史内核输入|
|`efi/tests/simple_guest*_host.sh`|旧版加载器、分发、I/O、UART 的测试包装脚本及对应 HV 模型已缺失|独立检查现存 ELF 的入口和段权限，明确报告原整机测试已退役|
|`tools/managed_run.py`|直接构建已缺少内核源码的旧 `managed-terminal`，依赖固化的 Linux 输入和旧 QEMU 配置|保留离线输入校验及历史命令构造函数。启动器返回 77，不创建目录和快照|

## 仍可构建的内容

`cmake --build <构建目录> --target guest-payloads` 构建全部十个独立 ELF，聚合目标 `efi_tests` 也包含这些负载。默认生产镜像不编译或打包这些负载。所有目标复用 freestanding 符号及静态构造段检查，链接脚本变更会触发重新链接。

- `simple-guest-payload` 和 `uart-guest-payload` 使用原始汇编与链接脚本。分别运行 `bash efi/tests/simple_guest_payload.sh simple` 和 `bash efi/tests/simple_guest_payload.sh uart` 检查入口、三个 LOAD 段的读写执行权限及不可执行栈。
- `mgmt-guest-` 前缀下有 `lifecycle`、`continuous`、`terminal`、`ept-probe`、`shell-probe`、`resume-probe`、`clock-pause` 和 `baseline-probe`。基线探针保留原有固定命令配置。
- 旧版 `simple_guest_host.sh`、`simple_guest_uart_host.sh` 仍执行独立负载检查，失败直接报错。成功后用 77 说明原整机测试已退役。上述证据只涉及静态构建与宿主检查，未执行来宾或验证硬件。
