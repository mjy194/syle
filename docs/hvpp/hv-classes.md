# HV 类图与执行路径

[系统架构](../ARCHITECTURE.md) · [VM 与设备](vm-design.md) · [导出接口](../../include/hv/)

实心菱形标记持有方，空心三角指向基类，虚线表示调用或编译期依赖。

## 1. 谁持有一台来宾的硬件状态

```mermaid
classDiagram
    direction TB
    class vmm {
        run_cpu()
        create_cpu()
        destroy_cpu()
    }
    class hv {
        host_ops _host_ops
        cpu_factory_fn _cpu_factory
        init_backend()
        create_domain()
    }
    class domain {
        init_slat()
        create_vp()
        destroy_vp()
        close()
    }
    class slat["domain::slat"] {
        acquire_managed()
        init_managed()
        borrow_mmu()
        close_managed()
        release_managed()
    }
    class view["domain::slat_view"] {
        map()
        xlate()
        sync()
        pub()
    }
    class guestCPU["syle::vcpu"] {
        step_on()
    }
    class vp {
        run_on()
        bind_pcpu()
        run_with_io()
        complete_io()
        inject_event()
    }
    class impl["detail::vp_impl‹Backend›"] {
        run_impl()
        destroy()
    }
    vmm *-- hv : _hv
    vmm *-- vm : _vm
    hv ..> domain : create_domain
    vm --> domain : _domain
    vm *-- guestCPU : 软件 vCPU
    guestCPU --> vp : 借用 _hw
    domain *-- "1" slat : _mem
    domain *-- "0..128" impl : 固定槽位
    vp <|-- impl
    hv ..> impl : 原位构造
    domain ..> view : 授予可撤销视图
    vmem *-- view : _mmu
```

`vmm` 管理对外可见的来宾生命周期。`hv` 保存宿主能力与工厂。[内核装配代码](../../krnl/hv_host_mach.cpp) 提供 `domain` 的存储，调用 `hv::create_domain` 取得二阶段页表槽位，再调用 `init_slat` 和 `attach_memory`。取得槽位时设 `slat_held`，挂接成功才设 `slat_ready`。

[memmgr](../../hvpp/vmm/memmgr.cpp) 通过 `domain::mapping_policy` 绑定域代次。`domain::slat_view` 在映射前核对物理页和访问上限，修改权限或缓存类型时按原 HPA 重新核对。根释放成功才解除该域的页面引用。显式共享的接收域独立持有引用。

Intel VP 在每次进入时借用 [entry_state](../../hvpp/hv/vmx/entry_state.hpp) 保存并恢复宿主寄存器。[Nested 上下文](../../hvpp/hv/vmx/vp_nested.cpp) 负责 VMCS02 的同步、运行和清除。超时后必须先确认原调用已退役，后续清除仍由原核执行。

每个 [硬件 CPU 槽位](../../hvpp/hv/domain.cpp) 固定占用同一地址空间的一份引用。工厂构造成功后，`domain::create_vp` 设置控制项，内核初始化复位寄存器，最后 [创建 VM 层的 vcpu](../../krnl/hv_host_mach.cpp)。128 是 `domain::kMaxCpus` 的容量上限。销毁时先解除 VM 层的挂接，再销毁硬件对象。

公开声明见 [hv.hpp](../../include/hv/hv.hpp)、[domain.hpp](../../include/hv/domain.hpp) 和 [vp.hpp](../../include/hv/vp.hpp)。`domain::state_type`、CPU 成员管理和内存断点都在 [domain.cpp](../../hvpp/hv/domain.cpp)。

[域私有 SLAT](../../hvpp/hv/slat.hpp) 管理受管根和视图撤销。[vmem](../../hvpp/vm/vmem/vmem.cpp) 通过 [slat_view](../../hvpp/hv/slat.cpp) 维护来宾地址映射。[VM](../../hvpp/vm/vm.cpp) 选择下一个软件 vCPU，域负责准入与成员保护。`get_vp` 返回借用指针，调用方须保证所在槽位持续有效。

## 2. Intel 后端如何执行一轮

```mermaid
classDiagram
    direction TB
    class impl["detail::vp_impl‹vmx::backend›"]
    class backend["vmx::backend"] {
        cpu_run()
        open_native_pcpu()
        attach_nested()
    }
    class core["vmx::session"] {
        open_native()
        load_vmcs()
        enter()
        read_exit()
        close_native()
    }
    class cpu["vmx::vp"] {
        bind()
        enter_once()
        consume_exit()
        drain_l2()
    }
    class nested["vp::nested_ctx"]
    class cpuLink["ept::cpu_link"]
    class permit["ept::run_permit"]
    class reader["ept::read_view"]
    class registry["ept::registry"]
    class ept["vmx::ept"]
    class mem["domain::slat"]
    impl *-- cpu : _state
    impl ..> backend : 静态调用
    backend ..> core : 宿主会话
    cpu --> core : 运行时绑定
    cpu *-- nested : _nested
    cpu *-- cpuLink : _ept_link
    cpuLink ..> permit : enter
    reader ..> permit : 借用本轮访问权
    cpu ..> reader : 补 EPT02
    mem ..> backend : MMU 函数表
    backend ..> registry : mmu_managed_*
    registry ..> ept : 按槽位管理
```

[hv_backend](../../hvpp/hv/backend/hv_backend.hpp) 是 C++20 concept。`Backend::cpu_state` 在 [VMX](../../hvpp/hv/vmx/vmx_backend.hpp) 中就是 `vmx::vp`。[SVM](../../hvpp/hv/svm/svm_backend.cpp) 可探测能力，但物理 CPU 启用、NPT 初始化与原生 VMRUN 路径尚未接通。

```mermaid
sequenceDiagram
    participant VM as vm
    participant SW as syle::vcpu
    participant D as domain
    participant HW as vp / impl
    participant V as vmx::vp
    participant P as vmx::session
    VM->>D: 建立 domain::turn
    alt 准入忙
        D-->>VM: busy → retry
    else 准入成功
        VM->>SW: step_on
        SW->>HW: 有 SIPI 时绑定并安装启动状态
        opt 有待注入中断
            SW->>HW: inject_event
        end
        SW->>D: run
        D->>HW: run_on → bind_for_run → run_with_io
        HW->>V: Backend::cpu_run → run
        V->>V: enter_once 取得 EPT 许可
        V->>P: 选 VMCS → prepare → enter
        P-->>V: read_exit / read_exit_fields
        V->>V: 释放 EPT 许可 → consume_exit
        V-->>HW: hv_status 与 hv_exit
        HW-->>SW: 识别断点或准备标量 PIO
        SW-->>VM: 同步处理完成，返回 exit_act
        VM->>D: 结束本轮
    end
```

[domain::turn](../../hvpp/hv/domain.cpp) 覆盖 [vm::run](../../hvpp/vm/vm.cpp) 内的同步退出处理，直到设备操作和 CPU 提交结束。[ept::run_permit](../../hvpp/hv/vmx/vp.cpp) 只覆盖硬件执行阶段。STOP 关闭后续准入，已获准的一轮可以完成。

## 3. VM-exit 交给谁

以下按 [VMX 退出](../../hvpp/hv/vmx/vp.cpp)、[通用 run_impl](../../hvpp/hv/backend/hv_backend.hpp)、[软件 vCPU 分派](../../hvpp/vm/vcpu/vcpu.cpp) 的先后顺序排列。

| 场景 | 处理路径 | 返回和边界 |
| --- | --- | --- |
| L1 执行 VMX 指令 | 已接入嵌套服务时，[consume_exit](../../hvpp/hv/vmx/vp_nested.cpp) 调用 `handle_l1_instruction`。启动 L2 时根据逻辑 VMCS12 准备执行用的 VMCS02 | 成功消费后返回 `none`，VM 继续运行 |
| L2 退出 | [refill_ept02](../../hvpp/hv/vmx/vp_nested.cpp) 可在当前许可内补映射。其余交给 [handle_l2_exit](../../hvpp/hv/vmx/vp_nested.cpp)，可续定时器分片或反射给 L1 | 成功处理的 L2 I/O 不进入普通来宾设备总线 |
| 内存断点 | 启用断点的非嵌套 VMX 域在已发布视图的 4 KiB 对齐未映射区间设点。[observe_breakpoint](../../hvpp/hv/domain.cpp) 验证 GPA 和最终数据访问类型 | 确认读写命中返回 `memory_breakpoint`，交上层停机处理。命中范围内语义不明返回 `hw_fault` |
| 普通标量 IN / OUT | [pio_retirement](../../hvpp/hv/hv.cpp) 发出一次性 ID → [bus::pio_stage](../../hvpp/vm/bus.cpp) → `complete_io` → 若已暂存则 `pio_finish` | 成功推进 RIP，IN 更新 RAX。干净拒绝释放 ID、保留 RIP，本轮返回 `fault`。设备故障或提交失败锁定故障 |
| 字符串 PIO | [step_on](../../hvpp/vm/vcpu/vcpu.cpp) 处理 INS / OUTS、REP 计数、方向和来宾地址 | 不生成标量 ID。按元素处理并维护进度 |
| MMIO 或剩余 EPT 违规 | [dispatch_mmio_exit](../../hvpp/vm/vcpu/vcpu.cpp) 解码并校验可模拟的访问，再调用 `bus::mmio_tx` | 提交成功返回 `cont`，失败返回 `fault`，致命错误锁定故障 |
| CPUID、MSR、HLT | [step_on](../../hvpp/vm/vcpu/vcpu.cpp) 响应 CPUID、处理 MSR 或标记暂停 | HLT 返回 `halt`，三重故障返回 `stop` |
| 定向 INIT / SIPI | 写 x2APIC ICR 经 VM 回调进入 [vm::dispatch_ipi_thunk](../../hvpp/vm/vm.cpp)。SIPI 向量暂存在目标软件 vCPU 的 `_pending_startup` | 目标 [vcpu::step_on](../../hvpp/vm/vcpu/vcpu.cpp) 下轮绑定并安装向量，绑定忙时归还待处理向量。等待 SIPI 时普通 IRQ 保留在软件侧 |

## 4. PCI 直通和回收

```mermaid
classDiagram
    direction LR
    devmgr ..> pci_slot : 分配回调
    pci_slot *-- function : 物理设备
    pci_slot *-- pt_device : 来宾设备
    function *-- pci_cfg_ops
    function *-- msix_table
    function *-- dma_mappings
    dma_mappings *-- iommu_ops
    pt_device ..> pt_host_cfg_ops : BAR 与中断回调
```

[devmgr](../../hvpp/vmm/devmgr.cpp) 选择槽位，[内核](../../krnl/hv_host_pci_vtd.cpp) 保存物理配置、探测 BAR、静默设备并建立 DMA 映射。[pt_device](../../hvpp/vm/devices/pt_device.cpp) 在陷入路径上处理来宾 MSI-X 表影子，普通 BAR 访问通过注入的回调到宿主。[dma_mappings](../../krnl/devices/pci/dma.cpp) 在 DMA 回滚未完成时保留记录，隔离期间拒绝新映射。

[krnl_bridge_release_all](../../krnl/hv_host_mach.cpp) 按以下依赖回收。

1. 静默设备、撤销 PCI / DMA。此阶段失败立即返回。
2. 拆除软件 vCPU，再逐核排空活动 L2、清除 VMCS02、销毁硬件 CPU。失败时保留槽位与内存引用，停止推进。
3. 先注销 PC 固件的 PIO/MMIO 路由，再尝试关闭总线。总线或块设备关闭失败会报告错误，独立的内存清理仍可继续。解除映射、关闭并分离 `vmem` 后，[domain::close](../../hvpp/hv/domain.cpp) 撤销视图、关闭并释放 Stage-2。仅在 `slat_held` 和 `slat_ready` 都清零后回收 RAM 授权。最后单独释放 VMCS02 背页，失败记录留待重试。

物理核的 [session](../../hvpp/hv/vmx/session.cpp) 由宿主资源生命周期管理。AP 上线与 VMX 启用分开。超时后，[通用 worker](../../krnl/cpu/workers.cpp) 的退役回执只说明被调方已停止使用参数。[并行轮次](../../krnl/hv_host_lifetime.hpp) 保留至所有已派发 AP 排空。活动根、宿主资源或显式启用的核未清空时，`shutdown_backend()` 返回 `busy`，保留清理所需的分派。

以上描述源码中的控制流，未据此推断宿主测试、QEMU 或真实硬件的运行结果。

## 5. 跨核与映射失效

| 观察结果 | 调用者可以做什么 |
|---|---|
| 目标离线、忙、确定未执行 | 释放本次尚未交付的参数，按上层规则重试 |
| 已完成 | 领取本次结果，另行检查 VMCLEAR、INVEPT 等操作是否成功 |
| 超时且未确认 | 保留参数、结果、域、VP、页表和相关物理页，禁止重复提交同一操作 |
| 目标故障或结果不可判定 | 隔离受影响资源，只有在证明硬件引用已解除后才允许回收 |

请求身份必须在所有提交者之间可区分，例如由槽管理者分配 `(目标核, 槽, 代次)`。完成记录保留到对应调用者确认领取。原核直调遵守相同的结果语义。`kick_pcpu` 只发通知；等待者不能持有目标回调所需的锁。

```text
Guest CPU    GVA ──Guest 页表──► GPA ──域的 SLAT──► 获授权的 HPA
直通设备                        IOVA ──IOMMU 域──► 已固定的 HPA
```

VMM 管理物理页授权。`vmem` 描述 GPA 区间和来宾用途。SLAT 校验授权、范围、权限与缓存属性，管理页表页及转换一致性。`vmem` 只借用受限视图，不能释放 SLAT 根，也不能把任意 HPA 加入映射。

例如域 A 和域 B 都可映射 GPA `0x1000`。两者使用各自的根和各自获准的物理页。仅在 VMM 显式授予共享权时才允许指向同一页。域内 VP 共用主根，Nested 可另持派生根。

撤销映射、收紧权限或复用页面时，SLAT 必须覆盖所有可能缓存旧转换的核，包括 BSP、历史运行核和当前核，或通过等价的代次检查阻止旧转换再次被使用。无法覆盖任一目标时保留旧 backing 并拒绝不安全的复用。`VMCLEAR` 处理单个控制结构，`INVEPT` 处理共享 EPT 转换，二者不能互相替代。

绑定物理核只表示资源归属。加载或选择 VMCS 成功后，本轮才能使用对应的执行凭据。再次选择会使旧凭据失效。恢复宿主状态后还要读取本次退出原因，区分成功进入、进入失败和宿主准备失败。宿主准备失败不能推进 L1 RIP。
