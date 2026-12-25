# VM 内存区域与 EPT

> 历史迁移记录。下文的源码路径、类型和测试结论对应当时的实现。现行代码见 [HV 类图](hv-classes.md) 与 [VM 设计](vm-design.md)。

## 对象关系

`vmem` 管理调用方提供的稳定 `region_slot[]`，每个有效槽保存一个 `mem_region`。
`vmem` 使用绑定的 `hv/ept.hpp` 中的 `ept`，不直接读写硬件页表项，也不引用整个 HV。
地址布局由装配方决定，组件没有 Windows/Linux、ROM 地址或 PCI 窗口常量。

`mem_region` 包含 GPA、长度、RAM/ROM/MMIO/reserved 分类、访问权限、缓存类型和后端。
后端可为连续 HPA、按区域偏移解析宿主页的不可变回调，或 trapped（不建立直接映射）。
区域类别不自动决定可访问性；reserved 可映射，MMIO 也可直通或陷入。
区域/回调及所引用的 RAM、设备对象必须存活到移除或关闭成功；组件不会释放后端内存。
分散后端可以提供 `cache_type(offset)`，表达逐页缓存策略；此时该回调覆盖区域的默认
`memory_type`。策略变化后调用 `refresh_types()` 重写叶项，再同步失效。
`large_pages` 允许装配方选择连续区间是否使用 2 MiB 叶项。

`vmem::add/find/remove/protect/refresh_types/synchronize/publish` 实现区域管理。remove/protect 以整个
已注册区域的起始 GPA 为单位；不在第一版中把区域描述拆成三个片段。
底层 EPT 支持任意页对齐子范围的 unmap/protect/retype，包含 2 MiB 叶项拆成 4 KiB。
添加前拒绝重叠、越界和无效配置；trapped 区域必须确认对应 EPT 范围为空。
映射开始后失败保留该区域和后端绑定并锁存失败，之后只能完成关闭，不能继续执行。
移除区域在失效同步完成前不解除后端绑定。设备异步使用者的停止仍由装配/执行协调方证明。

## 硬件实现

`hv/ept.cpp` 实现四级页表遍历、建表、查询、映射、撤销、权限及类型更新。
`ept::leaf` 为内部共用的基础叶项编码方法。GPA 限制为四级的 48 位，HPA 依据
显式传入的物理地址宽度检查。支持 4 KiB，以及声明硬件支持时的 2 MiB 页。
基线格式不启用 EPT A/D、execute-only、1 GiB、五级 EPT 或 mode-based execute。

重叠 map、包含空洞的 unmap/protect 在预检查时拒绝。分配/映射页表失败可能发生在
部分修改之后，此时保留所有页令牌并禁止恢复执行，不声称操作回滚成功。
部分大页修改先构造完整小页表，再替换父项；失败不会发布未初始化的小页表。
空页表保留到 close，不在编辑过程中回收，因此不会提前复用硬件可能缓存的页表页。

页表页提供者接收 level/GPA 放置提示，负责登记每一个分配令牌，即使随后的映射失败。
新页必须唯一、私有、WB、对齐并清零；map/owns 和分配记录在操作期间保持稳定。
EPT 生命周期负责发起最终 release_tables，提供者释放其所有页表令牌并保留失败项。
被映射的 Guest RAM/设备 HPA 不属于页表提供者的回收范围。

## 执行排他与失效

`ept_control` 在初始化时绑定可信回调，生命周期内保持不变且不得重入：

- quiescent：排除所有 vCPU 进入，并在整次编辑/同步期间保持排他；一次布尔检查不提供锁。
- invalidate：在所有使用过该 EPT 的物理 CPU 上完成所需失效，失败必须如实返回。
- detached：确认没有 VMCS、远端请求或其他执行来源仍可引用根。
- release_tables：回收提供者记录的所有页表页，部分失败保留令牌供重试。

编辑后 ready=false。安装/使用 EPTP 前必须经 publish；后续编辑在 synchronize 成功后
才能再次进入。首次发布前尚未被硬件使用，不需要对不存在的旧缓存执行失效。
关闭依次确认 quiescent/detached、完成必要失效、回收页表。同步失败不回收任何页；
部分回收失败后的重试不会再次拿已释放的根地址执行 INVEPT。

控制回调不等于已经实现调度器或 IPI 协议。本模块没有添加新的原生多核协调机制。
使用 `vmem` 的执行方必须检查 `vmem::ready()`，不能只绕过它检查底层 EPT。

## 现有调用点迁移

默认 VMM 的 `memory_binding` 现在持有 `ept`、稳定区域槽和后端绑定，向 VM 提供
统一的 `vmem`。旧 `vmem(hvmem&,...)` 路径及其固件 prepare/warm-reset 方法已移除。

- `fwm_prepare_backing()` 只分配原 bank 的页和复制镜像；装配层通过 `vmem::add()`
  登记低/高 RAM、变量 ROM 与代码 ROM，建立同一 EPT。固件地址常量留在装配层。
- PCI BAR 的直通片段和 trapped 孔洞登记为 MMIO 区域；撤销先完成同步，再移除绑定。
  现有 BAR 窗口校验仍由平台完成。MTRR 策略更新委托 `vmem::refresh_types()`。
- `vcpu` 直接借用已绑定 `vmem`，普通入口与 Windows executor 入口均检查 `ready()`；
  nested 的原生快速重入另查同一准入状态。VMM 禁止在已绑定 CPU 后补装内存，以免留下无门禁的 CPU。
- `fwm_cpp_synchronize()` 接入原生产更新点与 START 入口。`ept_control` 的停止检查
  验证控制 CPU、原生入口未 armed、CPU host 状态和 AP 通道 idle。控制器保持整次操作排他，
  不允许并发提交新入口；这些回调不是独立调度锁。
- invalidate 复用现有 `fmp_shared_invept()`：BSP 本地失效，所有活动 AP 提交并等待
  shootdown；一个通道失败仍等待其他已提交通道。未活动的会话须已按原生关闭协议完成
  detach/失效，或从未进入 VMX，不能凭手动清 active 位绕过。
- close 使用实际 VMCS/Nested/设备/DMA 拆除证明，再失效、回收。原 bank 是页所有权的
  唯一清单；该布局适配器在 release 回调中一起释放 RAM 和表页。部分回收失败保留清单，
  重试不向已释放的根执行 INVEPT。保留内存重启先 suspend，重置并重新 publish 后才可进入。
- 旧 ABI 的状态查询同时检查区域/EPT 失败，防止 backing 仍显示 published 时误走
  warm retain；映射失败必须进入完整清理。

旧独立 C 内存夹具仍可使用 `fwm_prepare()` 和借用 `hv_ept_view`，由其调用方负责同步；
默认运行器通过绑定的地址空间回调，不再绕过区域管理。镜像复制、固定布局、设备模型和
旧实验 `hv/ept.c`、nested EPT 仍各自保留，当前接入不等于完成这些模块的迁移。

## 验证范围

`hv/tests/ept_regions.sh` 覆盖四级映射、大页拆分、区域/后端及失败保留。
`hv/tests/memory_lifecycle.sh` 在普通与 Windows 配置使用真实默认绑定，验证 RAM/ROM
区域、MMIO 孔洞与大页、未发布/未同步时 vCPU 拒绝进入、失效失败重试、保留重启及部分回收。
`hv/tests/ept_execution_sync.sh` 提取生产控制回调，验证控制 CPU 排他、跨核确认、失败时
排空已提交请求，以及已关闭会话的处理。

验证结果：

- 完整宿主回归退出 0：`/tmp/syle-wire-full.log`。
- 最后补齐失败状态汇总后，普通及 Windows 内存生命周期再次通过：
  `/tmp/syle-wire-memory-final.log`、`/tmp/syle-wire-memory-windows-final.log`。
- 最终代码的 default/windows/runtime/debug 四种 image 构建退出 0：
  `/tmp/syle-wire-checked-{default,windows,runtime,debug}.log`。
- 四个构建副本的相关生产源码与工作树一致，最终内核 ELF 无未定义符号，`git diff --check` 通过。

尚未执行真实硬件 VM-entry 或 Guest 启动；未提交修改。
