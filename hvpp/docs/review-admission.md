# 第七阶段 CREATE 准入复核

|路径|修改前行为|调整|
|---|---|---|
|`krnl/boot/main.cpp`、`krnl/user/ring3.cpp`|先注册再上线 AP|注册只读宽度检查，调用时读取在线核数|
|`hvpp/vmm.cpp`、`hvpp/vmm.hpp`|新旧 CREATE 汇合后只检查通用编码|在设备回收和分配代次前检查每台机器的运行时限制|
|`krnl/hv_host_mach.cpp`|prepare 才解析默认值并检查宽度|准入和组装共用判定，探针固定单槽单 vCPU 双宿主核|
|`user/mgmt/firmware_multi.inc`|所有创建错误均显示 failed|明确报告非法宽度，保留空槽供重新选择|
|`hvpp/tests/multi_vm_pool.cpp`、`user/mgmt/tests/firmware_multi.c`|只覆盖通用上限|验证拒绝无副作用、重建与退出|

## 准入和回收

管理菜单允许暂存 0–4，0 恢复启动默认值。创建时 VMM 先校验完整的 64 位参数和槽位策略，再通过只读回调检查实际宽度。普通单机保留 1–128 的分时能力。多机按在线核数限制每台 VM，允许总宽度超过在线核数。拒绝返回 `-SYLE_GUEST_EINVAL`，此时没有待回收句柄，`r` 显示 `unavailable`。未配置回滚、AP 退役与探针约束分别见 [Machine](review-rollback.md)、[AP](review-ap.md)、[探针](review-probe.md)。

## 验证记录

- 结构检查通过架构闭包、`git diff --check` 及 Host Glue、VMM、Machine 的探针构建 `-O1`、`-O2` 和 `ld -r`，未见构造段或 C++ 运行库辅助依赖。
- 宿主套件通过。新旧调用及直接 VMM 调用均覆盖非法宽度，合法代次连续。真实 worker 邮箱的超时故障由宿主测试注入。
- QEMU KVM 两核双槽上 `4cr1cq` 首次合法创建为第 1 代，`4c1cd1cq` 重建为第 2 代。均返回 0，页数从 `0x208` 回到 `0x208`。两台双 vCPU Linux 和三槽 A/C 双 Nested 也分别恢复到 `0x208`、`0x309` 页。
- M4 临时 ESP 写入 `3 2 1 1 0` 后收到 `ERROR.RUNTIME_PROFILE`。正常探针和普通单机均完成 Nested、普通、Nested 三代。串口客户端在相邻字节之间限速，末字节之后由接收方核对退出回执，避免 QEMU 立即退出时误报断连。
- 本轮未在物理硬件上验证，未在 KVM 中强制制造 AP 超时。
