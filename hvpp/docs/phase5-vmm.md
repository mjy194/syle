# M18 双槽管理的归属与验收

## 迁移前核对

| 原入口 | 现有职责 | 双槽归属 |
|---|---|---|
| `hvpp/vmm.cpp` 中的 `management()` 与 C 入口 | 唯一静态 VMM 和单 BSP 同步调用 | 主槽保留原存储。`SYLE_MULTI_VM` 下固定增加一个次槽，VMM 层按正句柄分派，单 BSP 管理入口串行化两槽操作 |
| `vmm::call` 与 `vm::call_locked` | 校验、设备排空、代次推进、VM 状态及后端回调 | 各槽独立 VMM、HV、memmgr、devmgr 与 VM。保留单槽操作和状态机。主代次上界为 `2^62-1`，次槽从 `2^62+1` 开始，均不回绕 |
| `hv_management_register_service` | 默认注册到主 HV | CREATE 后端回调中的服务注册随当次目标实例，常规平台接线也可直接调用对应 `vmm::register_service` |
| `hv_enable`、`hv_disable`、`hv_management_exit` | 管理整机资源 | 先启主再启次，按反序释放。次槽失败时保留依赖的主槽资源和重试入口。单槽 REAP 不关闭全机资源 |
| `include/syle/guest_control.h` | 16–25 号操作 | 可选增加 26–28，依次创建普通次槽、单独回收次槽、以主次句柄发起一轮执行。原数值不变 |
| `SYLE_GUEST_ROUND` | 新操作 | 先检查两个句柄和 RUNNING 状态，再各执行一次 STEP。执行顺序轮换。Host 可注入并行执行与排空回调，VMM 持有固定常驻参数。AP 迟到期间禁止读取结果或复用实例 |

## 验收约束

覆盖旧句柄、错误参数、主次服务身份、失败创建和销毁、独立暂停恢复、独立隔离和重建、并行回调重复调用、迟到 AP 和全机释放重试。宿主测试使用模拟平台回调，硬件执行证据由 Host Glue 集成验收记录。

## 实现与复测

`register_machine` 成功后调用 `register_secondary`，两者都须在 `hv_enable` 前完成。注册失败时调用 `hv_management_exit` 排空已注册实例，失败仍可重试退出。启用过程中资源申请失败会反向回滚，释放失败进入排空阶段，此时需先成功执行 `hv_disable` 才能重新启用。常规单槽 `DESTROY` 和 `REAP` 只操作该槽。

未注册执行器时，ROUND 在管理核按轮次交替先后执行。注册 `register_round_executor(execute, context, drain)` 后，执行器接收两个常驻参数，按参数调用 `step`。单独启动或推进次槽时，主参数为 `nullptr`。返回 `true` 表示所有工作已结束，VMM 将核对每个目标只执行一次。STEP 错误优先于关机状态。返回 `false` 表示执行器失败，VMM 直接返回 `-SYLE_GUEST_EBACKEND`。若有迟到工作，平台必须提供 `drain`，排空前其他操作返回 `-SYLE_GUEST_EBUSY`。`hv_management_powered_off` 保留主槽语义，两槽各自的状态用 `STATUS(handle, 0)` 查询。

`sh hv/tests/multi_vm.sh` 在 ASan/UBSan 下通过，覆盖 32 轮串行交替、64 轮交替销毁重建及双线程执行、次槽单独派发、执行器漏调和重复调用、两种超时后的延迟执行、申请和释放失败重试。`sh krnl/tests/guest_control.sh` 原有回归通过。`SYLE_MULTI_VM` 下内核 O1/O2 的 `vmm.cpp` 对象无构造析构段、原子辅助函数或 C++ 运行库依赖。
