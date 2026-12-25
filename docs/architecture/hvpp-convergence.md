# HVPP 架构收敛目标

> 历史迁移记录。下文的源码路径、类型和测试结论对应当时的实现。现行代码见 [HV 类图](../../hvpp/docs/hv-classes.md) 与 [VM 设计](../../hvpp/docs/vm-design.md)。

基线：`f53d664`。本轮按生产行为与对象职责一致的原则推进，不以目录移动或测试接口存在作为完成依据。

| 目标 | 验收标准 | 状态 |
| --- | --- | --- |
| 1. VM 退出分发 | 生产退出经过 VM 持有的 dispatcher，逐项移除旧 fallback；保留指令准入与提交顺序 | 已完成 |
| 2. vCPU 退出结果 | vCPU 返回明确退出快照，VM 组织执行和路由，替换 fetch_exit 与旧 round 的通用协调 | 已完成 |
| 3. 执行与销毁互斥 | 关闭禁止新引用，等待在途调用退出，失败保留对象；旧 generation 句柄不可访问新 VM | 已完成 |
| 4. 类型化设备所有权 | VM 通过有类型成员拥有设备集合及状态，去掉固定字节缓冲区与 compat 工厂 | 已完成 |
| 5. 硬件内存去固件化 | hvmem 仅管理物理资源，镜像/布局/重置在装配层；减少 compat 业务 | 已完成 |


本轮五项目标已全部验收完成。最终完整宿主回归 `/tmp/syle-ap-repeat-contracts.log` 退出码 0；default/windows/runtime 镜像构建通过，依赖与格式检查通过。以下分阶段记录保留迁移过程，当前状态以此表及文末最终验收矩阵为准。随后已用 QEMU/KVM 验证 Windows 11 启动到桌面，见文末。改动未提交或推送。

验证：每个独立改动运行对应宿主契约测试；生产整合后执行完整宿主测试、依赖审计及 default/windows/runtime 镜像构建。宿主测试和构建不等同于真实 Guest 启动验证。

## 第一阶段进展

- 生产 `dispatch()` 已经通过绑定的 VM dispatcher，原指令处理暂留一个 fallback；尚未完成逐项 handler 迁移。
- 同一处理器计划允许幂等重绑定，以保留 backend warm restart；拒绝更换处理器或恢复已失败 dispatcher。
- 设备访问先获得事务锁再读取设备失败状态，消除这部分锁外读取。绑定/关闭/销毁仍需整体引用协议。
- `VM_EXIT_YIELD` 保留到运行结果，立即结束当前预算；空 runnable 回调在调用前拒绝。
- 目标 2、3、4、5 尚未完成；不以新增适配接口代替目标验收。

## 第二阶段进展

- 运行句柄改为值类型 `{owner, generation}`，每次设备集合创建发布新代次。VMM 存储须比所有发行的句柄活得更久。
- 上下文接口在整个调用期间持有运行引用；关闭先拒绝新引用，在途引用未归还时保留对象并返回失败，后续可重试。
- 同时覆盖旧的单例 PIO/MMIO/poll 包装接口，避免从旧入口绕过引用协议。
- VM 使用 `object_slot<vdev>` 持有设备集合；移除固定字节存储和 compat 构造/析构工厂。具体设备状态仍从 firmware 借用。
- 已增加回调内解绑拒绝、解绑后重建旧代次拒绝，以及跨线程关闭/排空/重开测试。

后续重点：迁移生产 handler，建立 vCPU 退出快照；收回实际设备状态；让硬件内存层脱离固件记录与镜像操作。当前不宣称五项全部完成，也不宣称整个管理层已支持任意并发控制。

## 当前增量验证

完整宿主契约测试通过（`/tmp/syle-converge-final-contracts.log`）；default、windows、runtime 三种镜像构建通过，未解析符号为空。格式检查和静态依赖审计通过。没有进行真实 Guest 启动验证。改动尚未提交。

## 第三阶段：内存职责分离

- `hv/hvmem` 与 `hv/mem_coord` 改为通用物理 backing/消费者生命周期，移除 `firmware_memory`、固件函数及 OS 条件分支。
- 新增 `boot/firmware_memory_owner`，负责 CODE/VARS 准备、暖重启、旧库存检查和 ABI 状态转换；持有通用 `hvmem`。
- 固件 C 接口从 `hv/memory_api.h` 迁到 `mach/mach_mem_api.h`，没有保留转发头。
- `memory_binding` 负责将物理 backing、EPT、逻辑区域与平台规划组合，查询失败合并逻辑从 compat 收回对象。
- 新增独立 `hvmem` 测试，无须链接固件代码；覆盖准备部分失败、释放重试、消费者拒绝、保留重初始化与失败后的发布义务。

第三阶段验证：独立 hvmem 契约、native/windows 内存生命周期、完整宿主测试通过（`/tmp/syle-mem-contracts.log`）；default/windows/runtime 镜像构建通过，无未解析符号；格式、依赖及内存边界审计通过。没有进行真实 Guest 启动验证。

## 第四阶段：设备状态归 VM 所有

- 新增 `vm_device_state`，由 VM 内部 `vdev` 直接持有 PIC、PIT2、HPET（含提交/IRQ 状态）和 legacy ISA 域（含 PIT0/UART）及初始化标记。
- `firmware_vm_devices` 删除这些内嵌状态，改为明确借用状态银行。CREATE 在平台初始化前取得 VM-owned bank；释放成功后撤销借用。
- 保留既有设备初始化、IRQ 与指令提交顺序；旧适配器和宿主夹具更新为显式借用，不加入生产全局备用银行。独立旧实验程序拥有自己的实验银行。
- 对象测试使用真实 VM-owned bank 验证双 VM 隔离、重复创建拒绝、销毁后重建清零和新代次。
- PCI、RTC、PS/2、IOAPIC、磁盘等平台状态仍需进一步明确对象边界，本阶段不宣称所有虚拟平台设备都已迁移。

第四阶段验证：专项设备状态、所有权、重建测试通过；完整宿主测试前半段通过，修正 runtime_priority 的旧假对象布局后，从失败位置继续至全部后续测试通过（`/tmp/syle-device-state-contracts.log`、`/tmp/syle-device-state-rest.log`）。default/windows/runtime 镜像构建通过，未解析符号为空；格式和依赖检查通过。没有真实 Guest 启动验证。

## 第五阶段：vCPU 退出快照

- 原生进入路径在执行 VM-entry 的物理 CPU 上采集退出快照，记录 VMCS 身份及可用字段位；采集前后身份不一致、读取失败或 VM-entry failure 均不发布快照。
- `vcpu::run_exit()` 返回状态与退出信息，成功恢复 Host 状态后才发布；每轮先清除旧快照，缺少新快照时失败并禁止重放。
- 维持原生 `enter` 的执行回执语义；快照采集失败不把已经执行的 Guest 误报为未执行。
- 新增失败注入、可选字段、身份切换与旧快照拒绝测试。原有 `run()` 保留迁移期调用；`fetch_exit` 和 firmware round 尚未替换。
- 后续接入 VM 运行时须明确区分逻辑 vCPU ID 与事务锁的物理执行者 ID，不能直接以逻辑编号替换生产锁身份。

第五阶段验证：退出快照、vCPU 绑定及 native/windows CPU 状态专项测试通过；完整宿主测试通过（`/tmp/syle-exit-contracts.log`）；default/windows/runtime 镜像构建通过，未解析符号为空；格式与依赖审计通过。未进行真实 Guest 启动验证。目标 2 仍在推进，尚未完成生产执行协调替换。

## 第六阶段：VM 直接运行 vCPU

- 删除 `fetch_exit_fn` 与 `step_exits`，改为 VM 使用明确的进入绑定运行自身持有的 vCPU，再消费 `run_exit()` 返回的退出快照。外部绑定描述进入所需操作和执行者，不负责伪造或二次抓取退出信息。
- `vm_exit_info.cpu_id` 明确为逻辑 vCPU 编号，新增 `owner_cpu` 表示被固定的物理执行者；dispatcher 和设备事务使用后者识别重入。生产 C 分发入口同步区分这两个编号。
- 新运行链覆盖整个调度、进入、退出分发的运行引用；回调中关闭准入会保留设备，停止后续进入，引用归还后才能释放。
- 架构测试从合成退出回调改为实际 VM-owned vCPU、Host 状态切换及 native 快照链，验证 PAUSE 调度、HPET 访问、缺失快照拒绝和运行中解绑保留。SMP 测试使用相同逻辑编号、不同物理执行者，重入测试使用不同逻辑编号、相同执行者。
- 此阶段仍不将生产 firmware round 视为已替换：生产进入仍有 IRQ 回执、嵌套进入和组提交顺序，需要继续迁移通用协调。

生产补充：AP `firmware_ap_dispatch_entry` 也经 VM dispatcher 后才进入旧 AP handler；原 BSP 入口始终标记逻辑 vCPU 0，不能借用用于迭代 AP 的 `selected_ap`。当前平台在 BSP 协调器上进行退出与设备分发，因此这些事务使用协调器 0；VMCS 所在的远端 lane 只用于硬件读写，不能当作回调的执行者身份。旧 BSP/AP fallback 尚需逐项迁移。

第六阶段验证：完整宿主测试通过（`/tmp/syle-owned-run-contracts.log`）；随后新增 AP 生产路由的提取测试、HPET 和 legacy dispatch 所有权测试通过。最终 default/windows/runtime 镜像构建通过（`/tmp/syle-owned-run-ap-{0,1,2}.log`），未解析符号为空；格式和依赖审计通过。没有真实 Guest 启动验证，未提交。

## 第七阶段：平台设备状态收回 VM

- VM-owned 设备银行增加 PCI/PM、RTC 与提交 guard、PCI UART、POST、PS/2、IOAPIC 及 fw_cfg/RAM framebuffer 状态；`firmware_vm_devices` 删除对应内嵌对象，适配器显式借用同一稳定银行。
- PS/2 状态定义迁到 `vm/devices/ps2.h`，fw_cfg/RAM framebuffer 组合状态在 `vm/devices/fwcfg_state.h`；旧模型/适配函数继续使用同一类型，没有兼容转发文件。
- 继续保留原初始化和暖重启顺序；显示消费者在解绑设备银行前撤销，模型状态在重建时清零。测试增加全部新增状态的双 VM 隔离与重建验证。
- 磁盘 transport、Guest RAM 适配、host block/DMA 绑定及工作回执仍留在平台适配器，须保留关闭失败和暖重启资源保留契约后继续迁移。`identity` 是旧 CPU 协议处理的失败状态，也尚需明确归属。

第七阶段验证：完整宿主测试通过（`/tmp/syle-platform-bank-contracts.log`）；fw_cfg 与 RAM framebuffer 事务、PS/2、时钟、IOAPIC、磁盘 I/O/IRQ 路由及对象隔离/重建专项测试通过。最终 default/windows/runtime 镜像构建通过（`/tmp/syle-platform-bank-final-{0,1,2}.log`），未解析符号为空；格式与依赖审计通过。未进行真实 Guest 启动验证，改动未提交。

## 第八阶段：磁盘设备与后端生命周期分离

- VM-owned 银行现在持有只读/可写 transport、访问 guard 和异步工作回执；平台适配器只借用选定 transport，存储后端绑定与 Guest RAM 适配仍由装配层控制。两种 transport 都有固定类型存储，不在 VM 内增加 profile 条件分支或运行时分配。
- 引入磁盘 attachment 状态：初始化启用 Guest RAM 访问前标记，只有工作排空、RAM 适配撤销后才能清除；vdev 在 attachment、访问事务或后台工作仍活动时拒绝 retire，析构时也检查这些义务。
- 释放前先拒绝仍活动的任务，再关闭 DMA/后端，随后撤销 Guest RAM 访问并解除 attachment。暖重启保留后端绑定、销毁 Guest transport，重建时重新借用后端；无设备银行的暖重启间隙允许清理空闲后端，未完成工作仍保留并拒绝清理。
- 指令事务继续复制 transport 值进行 stage/commit/publish；没有把复制变为指针别名。解绑后日志使用预先取得的计数快照，撤销平台借用指针。
- 新增运行中设备保留、独立 guard/work 拒绝、重建清零，以及真实平台释放路径在任务/DMA 失败时保留银行的测试。

第八阶段验证：磁盘 I/O 两阶段提交、后端绑定/工作所有权、设备拒绝退休和实际平台释放失败保留测试通过；完整宿主测试通过（`/tmp/syle-block-owner-contracts.log`）。最终 default/windows/runtime 镜像构建通过（`/tmp/syle-block-owner-final-{0,1,2}.log`），未解析符号为空；格式与依赖审计通过。没有真实 Guest 启动验证，未提交。

## 第九阶段：生产 handler 独立注册

- BSP 抢占定时器、HLT、PAUSE 由 VM dispatcher 的专用槽位调用，旧 `dispatch_exit` 对这三类退出拒绝处理，避免出现第二条执行路径。
- 原 vectoring、CPL、RFLAGS、blocking、pending-debug 准入顺序提取为共享 `firmware_exit_admit`，frame 只传递已读取状态；没有放宽原有 profile 约束。
- 抢占定时器不推进 RIP；HLT 的写入成功后才发布 halt 状态；PAUSE 保留原事务和用户态检查。AP 抢占定时器从旧 AP 指令 switch 中移出，独立执行原 VMX timer 重装载。
- 生产提取测试验证真实注册表及共享准入代码，覆盖逐字段读取失败、无效 vectoring、CPL3、阻塞位、handler/VMWRITE 失败和 AP 委托。其余复杂 I/O、MMIO、CPU/嵌套指令仍保留 fallback，本阶段不宣称全部 handler 迁移完毕。

第九阶段验证：注册 handler 的 native/windows/debug-PF 提取测试通过；完整宿主测试通过（`/tmp/syle-handler-contracts.log`）。default/windows/runtime 镜像构建通过（`/tmp/syle-handler-{0,1,2}.log`），未解析符号为空；格式与依赖审计通过。没有真实 Guest 启动验证，未提交。

## 第十阶段：生产运行期间的对象保留

- `vm.run()` 对 begin 和所有回合持有运行引用，关闭准入后不再启动下一回合；已启动回合仍须先 join 并结算硬件回执。
- 解绑和销毁请求停止所有 vCPU；在运行引用归还前保留设备银行。VMM 在运行事务期间拒绝绑定/关闭 CPU 和重新绑定内存，覆盖退出后、分发前的空隙。
- generation 的读写改为原子操作，补充关闭/排空/重开与并发借用测试。
- 注册测试的模拟 prepare/release 补上真实设备集合的建立和解绑，与生产初始化契约一致；default/windows/runtime 注册测试通过。

## 第十一阶段：生产入口返回退出快照

- BSP、AP、并行组与嵌套进入点改为 `syle_vm_ctx_enter_cpu → vm::enter_cpu → vcpu::run_exit`。原生产文件不再直接调用状态码形式的 `lvs_run` / `syle_vcpu_run_with`。
- VM 验证运行代次、正在进行的执行事务、逻辑 CPU 与状态银行所有权，持有运行引用并返回本次状态及退出快照。Windows MSR-list executor 保持原有硬件保存/恢复路径。
- 每个执行银行保存本次返回的快照；BSP/AP 在结算原中断回执之后向 dispatcher 传递它，拒绝缺失快照、错误逻辑 CPU 和退出原因不一致。远端 AP 仍 join 后由物理协调 CPU 0 分发，硬件进入者与分发锁身份分别处理。
- 补充真实 C ABI 到 VM/vCPU 的测试：非运行期间调用、旧 generation、错误银行/CPU、普通与定制 executor、缺失新快照及运行期间关闭；生产分发提取测试覆盖快照不一致与协调者身份。
- 本阶段替换进入和快照传递链，旧 `firmware round` 的调度/事件回执协调及复杂指令 fallback 尚未移除，目标 1、2 保持进行中。

第十一阶段验证：专项执行链与生产分发测试通过；default/windows/runtime 镜像构建通过（`/tmp/syle-entry-final-{0,1,2}.log`），未解析符号为空；依赖审计通过。完整宿主测试通过（`/tmp/syle-entry-contracts.log`），格式检查通过。未进行真实 Guest 启动，改动未提交。

## 第十二阶段：设备退出与 CPUID 独立注册

- BSP PIO、EPT/MMIO、CPUID 分别由 `on_io`、`on_mmio`、`on_cpuid` 调用独立处理函数；删除旧 `dispatch_exit` 的对应分支，并显式拒绝再次从 fallback 处理这些退出。
- 通用指令状态检查提取为共享准入函数。PIO 仍先处理原两阶段提交适配，再检查其余端口的通用指令状态；MMIO 保留 RF 允许规则，RDTSC 保留原 STI shadow 例外。设备模型及硬件提交顺序未调整。
- CPUID 保留原模型查询、逻辑 CPU 身份、profile 修订和用户态 IP 处理；RIP 提交失败仍触发原失败路径。新增实际生产 CPUID 函数的宿主测试，覆盖输出、长度、TF 与提交失败。
- 注册测试覆盖新增三个槽位、处理失败不回退、共享指令准入规则；AP 保持原协调者分发及专用 AP 处理，不宣称 AP 大函数已经拆完。

第十二阶段验证：注册/准入/CPUID 和实际 retiring I/O 适配专项测试通过；三种镜像构建通过（`/tmp/syle-device-cpuid-{0,1,2}.log`）。完整宿主测试通过（`/tmp/syle-device-cpuid-contracts.log`）。尚未进行真实 Guest 启动，未提交。

## 第十三阶段：CR 与 MSR 退出独立注册

- `on_cr_access`、`on_rdmsr`、`on_wrmsr` 绑定独立生产处理函数；旧 fallback 删除对应分支并拒绝这些退出。
- CR8 保留独立指令准入，普通 CR 访问继续验证长度/编码和控制寄存器状态；CR3 提交、CR4.DE 前置校验与提交后读回顺序保持不变。
- RDMSR/WRMSR 将原分散处理链聚合，保留嵌套能力、PMU/PAT/MTRR、严格 GP、已有 MSR 模型、TSC、平台标识、APIC_BASE、EFER 的优先级。TSC 原执行体提取为共享函数，RDTSC 与 MSR 使用同一实现。
- 新增实际 CR 函数提取测试：读写、CR8 独立准入、错误编码、CR4.DE 逐次读取失败、提交失败及读回不一致。新增实际 MSR 函数提取测试：native/nested 匹配优先级、EFER 发布、APIC_BASE 失败保留、TSC 转交和不支持 MSR 拒绝。
- 新测试加入完整宿主测试入口。平台 handler 仍在原适配层，AP 处理及旧 round 协调继续迁移；不把独立注册等同于所有业务已迁入通用 C++ 对象。

第十三阶段验证：CR、MSR、注册/准入专项测试通过；三种隔离镜像构建通过（`/tmp/syle-cr-msr-final-{default,windows,runtime}.log`），完整宿主测试通过（`/tmp/syle-cr-msr-contracts.log`，包含新增 CR/MSR 测试）；格式、依赖审计及未解析符号检查通过。之前 `/tmp` 构建目录已消失，本阶段用 `m2/build.py` 重建 default/windows/runtime，其中后两种覆盖并行与嵌套配置。未进行真实 Guest 启动，未提交。

## 第十四阶段：移除生产通用退出 fallback

- VM dispatcher 增加 INVLPG、RDPMC、RDTSC、DR、WBINVD、XSETBV 与 VMX 指令槽位；同一绑定的幂等检查覆盖全部新槽位，VMX 槽位只接收现有模型支持的 VMX 退出编号集合。
- 删除 BSP `dispatch_exit` 与 fallback 回调，生产注册表不再绑定 `on_fallback`。异常、调试寄存器、计数器、缓存维护及嵌套 VMX 分别进入独立处理函数；未注册退出返回 `UNHANDLED` 并由生产运行链拒绝继续。
- 共用准入 frame 显式携带退出原因，VMX handler 使用已校验原因。保留调试寄存器独立准入、RDTSC STI shadow 例外、XSETBV/RDPMC 的 GP 注入与硬件提交、异常失败状态和缓存维护顺序。
- AP 已支持的退出类型均有对应槽位，仍由物理协调者调用原 AP 指令处理函数。AP 大函数和 round 内特殊 IRQ/TPR 处理尚未拆完，因此目标 1 保持进行中。
- 新增逐槽位路由与绑定变更拒绝测试；实际指令函数提取测试覆盖 native/windows/nested 组合，链接真实 PMU 模型验证 RDPMC，并验证 XSETBV 效果、GP 与提交失败。生产注册测试断言无 fallback，未知退出不被处理；保留实际 BSP/AP 快照分发测试。

第十四阶段验证：专项测试与三种镜像构建通过（`/tmp/syle-explicit-exits-{default,windows,runtime}.log`）；完整宿主测试通过（`/tmp/syle-explicit-exits-contracts.log`，包含新增指令处理测试）。格式、依赖和未解析符号检查通过；生产源码确认旧 BSP 分发函数及 fallback 注册均已移除。没有真实 Guest 启动验证，未提交。

## 第十五阶段：特殊退出统一经过 VM 分发

- IRQ-window、外部中断、TPR-below-threshold 和诊断 MTF 退出注册专用 handler；删除运行回合中的对应处理分支及 `fmg_accounted` 跳转，成功退出统一经 dispatcher 后更新 resume/计数。
- 非 PIC 的 IRQ-window 只在 `fiw_after` 成功恢复原控制字段后发布一次性完成凭据，由 handler 消费；每次生产进入前清除凭据。PIC 路径保持 `gw_window_exit` 的真实字段校验及控制写入，失败保留 window 状态。
- 外部中断仍只对已启用的直通设备服务 Host IRQ；TPR/MTF 保留原 profile 准入。异步退出不增加原来跳过的逐指令日志和诊断字段采样。
- 专项测试使用真实 `gw_window_exit`，覆盖全部读取失败、写入失败保留、凭据消费/重放拒绝、新进入清除及 BSP 身份限制；四种 profile 组合验证外部中断和 TPR/MTF 准入。新增测试纳入完整宿主入口。
- 中断回执结算仍在原进入后的先后顺序中；AP 调度、并行组和嵌套执行协调仍由旧 round 组织，目标 2 未完成。

第十五阶段验证：专项测试与三种镜像构建通过（`/tmp/syle-async-exits-{default,windows,runtime}.log`），完整宿主测试通过（`/tmp/syle-async-exits-contracts.log`）。格式、依赖审计及未解析符号检查通过。未进行真实 Guest 启动，未提交。

## 第十六阶段：VM 驱动生产执行阶段

- `vm_run_ops` 的单一 round 回调替换为有序阶段数组，VM 校验阶段连续性和完整绑定一致性，负责依序调用、预算/完成余量检查及终止传播。
- 各阶段返回前必须 join 远端执行并结算其硬件事务；关闭运行准入或事务失败后，VM 不再启动后续阶段。累计消耗不得回退，完成余量属于整个周期，不会因新增阶段重复获得。
- 删除生产 `fmg_run_round`，拆为服务/停止检查、AP 选择与运行、BSP 主执行及最终退出分发四个阶段，由 VM 组织。跨阶段的并行候选和调度决定由 VM 所属 `firmware_smp_state` 持有，在 peer 阶段完成后发布，没有新增运行全局状态。
- BSP 主执行只在回执结算和 peer join 后发布待分发退出，VM 调度最后阶段完成退出分发、resume 与计数；没有待分发退出的空闲/嵌套路径跳过该阶段的实际处理。保留原 AP 顺序/轮换、嵌套间隔和 BSP 消耗统计。BSP 阶段内部的进入、结算、短 burst 和并行组仍需细分；本阶段未宣称整个运行协调已经迁入通用对象。
- 更新生产安装/注册测试以验证实际四阶段绑定，新增 VM 多阶段测试覆盖顺序、提前 YIELD/IDLE/RESET、阶段失败、累计消耗回退、完成余量超额、关闭途中禁止下一阶段及绑定空洞/更换拒绝。

第十六阶段验证：阶段调度与四阶段安装/注册专项测试通过；完整宿主测试通过（`/tmp/syle-execution-stages-contracts.log`），最终四阶段三种镜像构建通过（`/tmp/syle-four-stages-{default,windows,runtime}.log`）。未进行真实 Guest 启动，未提交。

## 第十七阶段：直接 step 执行的运行引用

- `vm::step()` 与 `vm::run()` 一样，在选择 CPU 和执行切片的整个期间持有运行引用；未建立设备集合或已关闭准入时拒绝执行。
- 选择回调中关闭准入后不再调用其他候选 CPU 的业务回调，也不进入切片；切片中关闭后禁止下一切片。解绑保留设备直到引用归还，随后可重试释放。
- 原纯调度测试建立真实设备集合，补充选择阶段和执行阶段关闭、运行中设备保留、关闭后再次调用拒绝的回归测试。退出分发集成测试链接真实设备实现。

第十七阶段验证：调度/分发专项测试通过，补充选择回调关闭检查后的调度测试通过（`/tmp/syle-step-lease-final.log`）；最终三种镜像构建通过（`/tmp/syle-step-admission-{default,windows,runtime}.log`），依赖审计通过。完整宿主回归通过（`/tmp/syle-step-admission-contracts.log`）。未进行真实 Guest 启动，未提交。

## 第十八阶段：回执后的 AP 执行与通用 RDPMC 迁移

- 生产执行链增加独立 peer-completion 阶段：BSP 结算回执并发布待分发退出，VM 驱动后续 AP 执行/排空，再启动 BSP 最终退出分发。关闭或失败会阻止后续阶段；无实际 BSP 退出的空闲/嵌套路径跳过此阶段。
- 原并行候选过滤、运行时本地 AP 轮换、组内回执结算和单 AP 路径保持原顺序。跨阶段决定保存在 VM 所属 SMP 状态中；BSP 进入之前启动的并行组仍在同一阶段内 join。
- AP RDPMC 分支拆为独立处理函数，和 BSP 共用 `hvpp/vm/vcpu/ext/pmu.cpp` 的指令提交实现。C++ 实现负责长度检查、PMU 权限、计数器输出和 VMCS 提交，平台适配器负责输入采样与 GP 注入；不引入 Guest OS 宏。
- 保留原先寄存器发布与硬件写入顺序，提交失败必须由上层 fail-stop。新增测试覆盖 RF 清除失败、RIP 写入失败、用户态 PCE 权限、不可用 PMU 及非法长度；实际 peer 阶段提取测试覆盖四种配置和失败保留。

第十八阶段验证：五阶段安装/注册、peer 阶段及指令专项测试通过；三种镜像构建通过（`/tmp/syle-pmu-{default,windows,runtime}.log`）。该轮完整回归在旧 dispatcher 提取夹具处失败（`/tmp/syle-peer-pmu-contracts.log`）：AP 函数拆分后，夹具误将相邻新增函数一起提取。第十九阶段已修正提取边界并重新运行。BSP 进入/回执主体及 AP 其他指令业务仍需迁移，没有真实 Guest 启动验证，未提交。

AP 分支拆分补充：CR、WBINVD、DR、HLT、PAUSE 各自成为独立处理函数，保留原准入、GPR 映射、RIP 提交和平台调度顺序。新增实际 AP CR/HLT 函数提取测试，覆盖 RSP 特殊映射、状态读取失败、阻塞位清理及提交失败；专项测试通过，三种镜像构建通过（`/tmp/syle-ap-split-{default,windows,runtime}.log`）。其余 AP PIO、CPUID、MSR、TSC 和嵌套指令仍在原分发主体，尚未宣布目标 1、2 完成。

## 第十九阶段：AP 剩余五类指令处理迁入 C++

- `vm/vcpu/instructions.*` 接管 CPUID 输出发布和 RIP 提交、TSC 读写/offset 计算/RF 清除、MSR 模型优先级与扩展路径/EFER/APIC_BASE，以及嵌套指令的 CPL、阻塞、vectoring 准入及执行转交。
- `vm/devices/pio_router.*` 接管 PIO 端口选择、指令编码/权限检查、设备 poll、RTC 状态采样及 PCI 配置空间路由。PCI 映射表由平台装配提供；该模块没有固件全局对象、Guest OS 条件宏或写死的 PCI 设备地址。
- 生产 AP 函数删除上述五类内联业务，直接使用新 C++ API；平台适配器连接原 CPUID profile、设备模型、MSR 模型及 nested VMCS 模型。保留 nested MSR 优先于 TSC、TSC 优先于普通 MSR 的顺序。
- 公共接口限定独占 CPU、借用参数的生存期和部分提交失败后停止契约。没有新建 compat 层，没有堆分配或动态全局构造。
- 新增真实 C++ 实现的状态/失败测试，以及四种配置的真实 AP 分发函数提取测试。覆盖 CPU 权限、字段读取失败、RF/RIP 写入失败、model/extended 优先级、GP 注入、无效嵌套准入、设备路由优先级和自定义 PCI 布局。
- 修正旧 dispatcher 提取测试：只提取 timer 函数自身，避免依赖 timer 与 AP dispatcher 在文件中相邻。

第十九阶段验证：上述专项测试通过；最终 default/windows/runtime 镜像构建通过（`/tmp/syle-instructions-final-{default,windows,runtime}.log`）。完整宿主回归通过（`/tmp/syle-all-instructions-contracts.log`，包括新增通用指令、PIO 路由与实际 AP 分发测试）；格式、依赖审计及未解析符号检查通过。BSP 运行协调等其他收敛目标仍独立跟踪，未进行真实 Guest 启动验证，未提交。

## 第二十阶段：VM 拥有 bounded burst 执行协调

- `vm::burst` 统一执行次数上限、退出计数、dispatch -> enter 顺序和溢出检查；只有当前 generation 的活动 VM run 可调用。运行引用覆盖所有回调，关闭或事务失败阻止下一次回调，递归 burst 导致 sticky failure。
- BSP 的时钟读取 burst 与嵌套寄存器 burst 均改用此 C++ 执行器，删除平台内的对应 for 循环。适配器只提供候选判断、退出分发和一次进入；嵌套进入未返回退出时结束 burst 并回到原回执结算路径。
- 时钟 burst 移到回执完成后的独立生产阶段，由 VM 在它与 peer-completion 之间检查关闭状态。保留最多三次完成余量；嵌套 burst 保留最多十六次和剩余预算限制。
- VM 测试覆盖 bounded execution、候选终止、分发/进入失败、计数溢出、旧 generation、非运行调用、三个回调位置关闭，以及递归调用禁止重放。实际生产适配器测试覆盖预算和 non-exit 回执交接；安装测试验证六阶段绑定。

第二十阶段验证：VM 调度、burst 适配器、安装/注册及生产分发专项测试通过；三种最终镜像构建通过（`/tmp/syle-burst-final-{default,windows,runtime}.log`），格式和依赖审计通过；完整宿主回归运行中（`/tmp/syle-burst-contracts.log`）。BSP 进入/中断回执主体仍有平台协调，目标 2 未宣告完成。未进行真实 Guest 启动，未提交。

## 第二十一阶段：设备发布顺序与直接分发引用

- 审计发现 `emplace_devices` 先 open 运行 gate 后发布 `_devices`，且 `create_devices` 在 open 后二次绑定自有状态。统一为私有 install 路径：构造银行、完成最终绑定、发布 `_devices`，最后通过 gate 的 release 操作开放准入；失败回滚清除指针和对象。
- 直接 `vm::dispatch_exit` 也持有运行引用，关闭中的直接调用被拒绝；handler 内发起解绑保留设备直到调用结束。原 C ABI 的 generation 检查仍保留。
- 组件裸视图明确要求活动运行借用或串行管理所有权。当前生产 C ABI 持有 generation 借用，生产阶段由 VM run 覆盖；管理装配仍要求外部串行控制，不承诺任意并行管理调用。
- `firmware_vm_devices` 中最后一份 CPU 失败状态 `fpid_state` 移入对应 vCPU execution bank，随 BSP 重置一次；设备适配器仅剩银行/transport 借用、Guest RAM 适配和 Host block 绑定，后二者维持显式关闭与失败保留。
- 新增跨线程反复构造/关闭/重开验证，借用成功必须看到完整设备对象，旧 generation 不得访问新银行；直接分发测试验证未建立银行拒绝、回调内解绑保留、关闭后递归/后续分发拒绝。

第二十一阶段验证：SMP、直接分发、运行 ABI、MSR 与安装/注册专项测试通过；三种镜像构建通过（`/tmp/syle-publication-{default,windows,runtime}.log`）。前一轮完整回归运行期间变更 CPU identity 归属，旧 MSR 夹具因字段位置不匹配失败；已同步夹具并重新启动完整回归（`/tmp/syle-publication-contracts.log`）。格式与依赖检查通过。未进行真实 Guest 启动，未提交。

## 第二十二阶段：回执消费本次 vCPU 退出证据

- 原生 `cpu_exit_capture` 在同一次 VMCS 身份验证区间内采集 IDT-vectoring 与 exit-interruption，增加显式 EVENTS 有效位；任何读取失败或字段宽度错误均不发布部分结果。新增字段位于快照末尾，不调整原生汇编字段偏移。
- `vcpu::run_exit` 将事件信息随本次返回结果传给 VM；`vm_exit_receipt_read` 校验逻辑 CPU、VMCS 身份、必要有效位及 VM-entry failure，失败清空输出，禁止复用上次证据。
- BSP 中断回执结算和时钟 burst 后的退出原因使用这份返回结果，删除对应重读退出字段的路径。硬件恢复、分页同步、PIC/LAPIC/异常回执的原顺序不变。
- 快照测试覆盖新字段读取失败、超宽值、身份变更、缺失有效位和错误 CPU/VMCS；vCPU 链测试验证事件信息从 native 到 VM 的传递。既有聚合测试初始化同步新 ABI 字段。

第二十二阶段验证：快照、vCPU 绑定、实际运行链、分发、SMP 及 burst 专项测试通过；三种镜像构建通过（`/tmp/syle-receipt-{default,windows,runtime}.log`），格式与依赖检查通过。前一轮完整回归在布局变更期间出现 nonpresent fixture 失败，固定当前源码后专项重跑通过；最终固定版本完整回归通过（`/tmp/syle-receipt-contracts.log`）。未进行真实 Guest 启动，未提交。

## 第二十三阶段：VM 控制进入—回执结算协议

- 新增 `vm::execute_entry`，只在当前 generation 的活动 VM run 中由协调者调用；同一引用覆盖执行和结算。执行返回成功后，即使关闭准入或发现递归失败，仍调用一次结算，然后报告失败。
- 执行无法提供完成证明时不盲目调用结算；原硬件/设备银行保持失败状态，外层运行事务 latch failure，禁止继续或重放。结算失败同样保留资源。
- BSP 原主体拆为平台准备、执行、结算：准备构建显式临时 entry frame，VM 调用 execution/settlement 回调。并行组的 join、嵌套 burst、native result、PIC/LAPIC/异常回执和最终退出发布维持原顺序。
- 新增 VM 层测试验证执行/结算顺序、两个阶段各自失败、执行或结算中关闭、递归调用、旧 generation、非运行调用和失败后的再次执行拒绝。实际 burst 适配器与六阶段安装测试保持通过。

第二十三阶段验证：专项测试与 default/windows/runtime 镜像构建通过（`/tmp/syle-entry-pair-final-{default,windows,runtime}.log`）；最终完整宿主回归待运行。剩余嵌套恢复与 AP 执行协调仍需按同一边界审计，不宣告整个目标完成。未进行真实 Guest 启动，未提交。

## 第二十四阶段：执行协议固定本次回调

- `execute_entry` 与 `burst` 在进入协议前复制回调表，保证一次执行使用同一 context 和函数集合。执行/候选回调修改原注册结构时，不得替换本次结算或后续进入操作。
- 新增实际 VM 调度测试：execute 清空原表后仍结算一次；burst 候选回调清空原表后仍按原协议完成三次 dispatch/enter。ASan/UBSan 专项测试通过，格式和 diff 检查通过。
- 第二十三阶段完整回归进程已消失，日志止于中段且没有可用终态记录，不计为通过。本轮重新执行完整回归并独立记录退出码。
- 嵌套恢复仍直接调用 `nested_execute_slice`，其中包含有界多次进入、退出处理与 L1 恢复；后续需区分 nested 硬件语义与通用 VM 执行协调，不能只套空结算回调来宣告迁移。

## 当前收尾边界审计

- 目标 1：`firmware_registered_exit` 已由 VM dispatcher 选定退出类别后转交 BSP/AP，生产注册表不绑定 `on_fallback`。AP 仍由 `firmware_ap_exit` 二次选择业务。它没有绕过 VM，但应继续消除重复分发。
- 目标 2：外层轮次已由 `vm::drive` 的有序阶段取代；BSP burst 和执行/结算协议已进入 VM。AP 的 `firmware_ap_dispatch_burst` 仍自持最多 16 次的进入/结算/分发循环，是下一项明确的通用协调迁移点。AP 的 `firmware_ap_collect_exit` 还重读 reason/qualification/RIP/vectoring，应统一消费本次退出快照。
- 嵌套执行：`nested_execute_slice` 内的 EPT02 填充、L1 拦截判定、L2 退出反射和 VMCS01 恢复属于嵌套机制；迁移循环必须保留预算耗尽时挂起 L2、恢复 L1 以及失败释放路径，不能简单套用 BSP 的空结算适配器。
- 目标 3：`runtime_gate` 的 close/borrow/generation、`dispose` 先关闭准入再 release、`unbind_devices` 排空后 retire，以及直接分发引用均已核对；管理操作仍按 VMM 串行所有权契约执行。失败时保留设备银行与状态，析构未退役对象会 fail-stop。
- 目标 4：`vm_device_state` 已实际持有 PIC/PIT/UART/HPET/PCI/RTC/PS2/IOAPIC/fwcfg/磁盘 transport 与 work；`vdev::retire` 拒绝尚未 detach 的磁盘和在途工作。`firmware_managed.inc` 在 RAM 适配器终止后撤销 attachment，再解绑 VM 设备。
- 本轮回调快照修正后的 default/windows/runtime 三种 image 构建均 exit 0；静态依赖审计通过。完整宿主回归 session 8112 已确认 exit 0，日志 `/tmp/syle-entry-snapshot-contracts.log`，终态文件 `/tmp/syle-entry-snapshot-contracts.status`。

## 第二十五阶段：AP 消费本次退出快照

- AP collect 从 vCPU 返回的 `vm_exit_info` 读取 reason/qualification/RIP 和中断回执，统一验证逻辑 CPU、VMCS、字段有效位和进入失败；删除该路径重复 VMREAD。GP 回执同样使用经过身份校验的快照。
- 保留 debug-PF、GP、LAPIC、分页同步的原结算顺序；异常与 WBINVD 的 qualification 加入原生快照，以保留原处理器的字段校验语义。
- 实际 AP collect 函数提取测试不提供 VMREAD，验证错 CPU/VMCS、缺失字段、进入失败、无部分发布及 GP/LAPIC 失败停止；普通与 Windows 两配置通过。原 GP 专项和原生快照测试通过。
- 前一阶段完整回归已通过。本阶段 default/windows/runtime 三种镜像构建均 exit 0（`/tmp/syle-ap-snapshot-{default,windows,runtime}.log`）；完整回归 session 42378 已确认 exit 0（`/tmp/syle-ap-snapshot-contracts.log`）。尚未真实启动 Guest。

目标 3、4 验收结论：运行引用关闭/排空/重开、旧 generation 拒绝、直接分发保留、设备发布顺序和实际状态归属已逐项核对；`syle-entry-snapshot-contracts` 完整回归 exit 0 覆盖对应生命周期、设备及 SMP 测试，三种镜像构建通过。按 VMM 串行管理、运行借用并发的既定契约，这两项目标完成；不扩展为任意并发管理支持。

## 第二十六阶段：注册路由直接选择 AP 处理器

- 删除生产 `firmware_ap_exit` 二次分类链，每个 VM 注册回调显式传入 AP handler；公共 AP 入口只校验身份、调用已选处理器并记录失败。
- 指令长度准入共享，MMIO/定时器和 debug-PF 维持原来的无指令长度路径；nested MSR > TSC > 普通 MSR 顺序不变。
- 四种 profile 的实际 AP 指令处理测试通过；注册表测试逐项验证 AP handler 选择（包括 VMX 指令组与读写 MSR），BSP/AP 身份及拒绝测试通过。default/windows/runtime 镜像构建均 exit 0，构建日志 `/tmp/syle-ap-route-{default,windows,runtime}.log`。
- 此批在隔离源码副本实现，前一轮完整回归确认完成后合入；继续进行工作区集成测试。

目标 1 验收结论：生产 BSP/AP 入口均经过 VM-owned dispatcher；注册表无 fallback，AP 二次分类已移除。逐类别注册选择、指令准入、优先级、错误身份及异步退出的实际生产函数测试通过，三种镜像已验证。第二十六阶段工作区集成测试全部通过，格式和 diff 检查通过。剩余目标 2 重点为 AP 连续执行控制的归属，不以新增路由接口替代运行协调迁移。

## 第二十七阶段：VM 拥有 AP 连续执行控制

- 新增协调者专用 `vm::repeat`：只允许活动 VM run 内当前 generation 调用，固定次数上限，逐片段检查关闭与 sticky failure；同一运行引用覆盖片段执行和回执结算。拒绝重入、空回调、零上限和非法结果。
- 删除 `firmware_ap_dispatch_burst` 中的 16 次循环，平台回调完成一次进入/收集/分发并返回继续或让出。已收集的首个回执、一次性 vector、nested register 快速路径、时钟连续读取及 Windows/runtime 时间预算维持原语义。
- VM 调度测试覆盖上限、提前让出、回调失败、关闭保留、重入、旧句柄、非活动调用和失败后禁止继续。实际 AP 回调在 default/nested/windows/runtime 四种配置验证首回执复用、vector 消耗、16 次嵌套边界及采样/准备/分发失败。专项测试全部通过。
- default/windows/runtime 三种 image 构建 exit 0，日志 `/tmp/syle-ap-repeat-{default,windows,runtime}.log`。完整宿主回归 session 85984 已确认 exit 0，日志 `/tmp/syle-ap-repeat-contracts.log`，终态 `/tmp/syle-ap-repeat-contracts.status`。

目标 2 的最终边界：生产 vCPU 返回一次性退出快照，BSP/AP 回执消费该结果；外层 run 的预算和有序阶段、BSP burst、BSP 进入/结算协议、AP 连续执行控制均由 VM 拥有。`fetch_exit`、旧 `.round` 注册和 AP 本地连续执行循环已消除。`nested_execute_slice` 保留的是一次嵌套指令内的 VMCS02/EPT02 执行、L2 退出反射与 VMCS01 恢复；它由活动 VM 调用保留资源，并在平台阶段返回前恢复 Host/L1 状态。它与原目标中替换 firmware round 的通用 VM 调度职责不同，不把整套嵌套 VMX 机制迁移新增为本轮验收条件。目标 2 已通过最终完整回归和逐项审计，确认完成。

## 最终验收证据矩阵

| 原始目标 | 当前生产实现 | 对应验证 |
| --- | --- | --- |
| VM 退出分发与减少 fallback | `vm::dispatch_exit` 持有运行引用；BSP `dispatch`、AP `firmware_ap_dispatch_entry` 进入同一 VM dispatcher；注册表显式选择 BSP/AP handler，无生产 fallback | `exit_dispatch`、`firmware_dispatch`、`registered_exits`、`async_exits` 及指令/PIO 专项 |
| vCPU 结果与执行协调 | `cpu_exit_capture -> vcpu::run_exit -> vm::enter_cpu` 发布本次快照；BSP/AP 消费经身份验证的结果；`vm::drive/execute_entry/burst/repeat` 负责阶段、预算和续跑，生产安装绑定六阶段 | `cpu_exit`、`vcpu_binding`、`cpu_state`、`vm_step_scheduler`、`firmware_install`、`burst_adapters`、`ap_exit_receipt`、`ap_continuation` |
| 运行引用、销毁、解绑与失效 | `runtime_gate` 的关闭/计数/generation；运行和桥接全程借用；VMM 拒绝在途绑定/关闭；失败保留和显式重试；VMM 存储覆盖已发行句柄生命期 | `instance`（含 cpp_management）、`runtime_abi_bridge`、`smp_concurrency`、`exit_dispatch`、内存/块设备生命周期测试 |
| 类型化设备与实际状态 | `vm::_owned_devices` 为 `object_slot<vdev>`；`vdev::_state` 持有实际模型与工作回执；发布后开放准入，排空后 retire，未 detach 的磁盘拒绝销毁 | `vclock_vdev`、`vm_step_scheduler`、`smp_concurrency`、PIC/HPET/PIT/UART/磁盘所有权测试 |
| hvmem 与 compat 收敛 | `hvmem` 只管理 `physical_backing_ops` 生命周期；`boot::firmware_memory_owner` 负责固件镜像/暖重启；compat 删除设备工厂及内存查询业务，保留 C ABI 转发 | 独立 `hvmem`、`memory_lifecycle`、`firmware_memory_owner`；按解析后的 include 路径审计 HV→VM 与 compat 泄漏均为 0 |

构建核对：三种 profile 的当前生产源文件与构建副本一致；实际 Ninja C++ 编译选项包含全部 freestanding 要求；三个 ELF 的 `nm -u` 均为空，均无 `.init_array/.ctors/.fini_array`。格式与 diff 检查通过。完整回归 session 85984 已终结，退出码文件为 0；日志覆盖全部核心及新增专项测试。尚未进行真实 Guest 启动验证。

## Windows 11 KVM 启动验证（2026-12-04）

- 用当前工作区构建普通 Windows 并行配置，4 vCPU、4 GiB Guest RAM。QEMU QMP `query-kvm` 确认 KVM 已启用，使用现有 Windows 磁盘的临时快照启动。
- 四核非嵌套配置首先暴露 `fmp_owner` 声明的条件范围错误，已把声明移到并行模式共有范围。修复该声明后，当前版本和重构前 `f53d664` 对照构建都在 `prepare.lapic_before` 停止。诊断记录 LAPIC 选中了固定 IPI `0x1f`，而注入事务拒绝了该向量。
- 注入、入口所有权和回执现统一接受 LAPIC 固定向量 `0x10..0xff`。外部设备 IRQ 的来源校验保留原范围。测试覆盖 `0x10..0x1f` 的排队、注入、回执和入口所有权。相关宿主测试、三种镜像构建和格式检查通过。
- 最终 QEMU/KVM 运行约 89 秒时拍到 Windows Welcome，131 秒时拍到 Windows 桌面。随后通过 Syle 管理入口退出，启动器状态 0，串口记录 `M2 closed`，页分配回到基线，EPT 与磁盘适配器完成释放。该次验证覆盖普通 Windows 启动及 Syle 退出。
- 证据目录 `/tmp/syle-win-kvm.6ymRSn/fixed-entry/`，包含 `windows-desktop.png`、`serial.log`、`kvm.json` 和 `run/affinity.json`。重构前对照日志位于 `/tmp/syle-win-kvm.6ymRSn/control2/serial.log`。
