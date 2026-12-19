# hvpp/hv 类图与运行路径

按 `433c9382` 的源码整理。主线是内核配置的 Intel VMX 后端。图中保留了直接调用 HV 的 VM、VMM 和内核类型，省略了寄存器布局、测试适配器和大部分值类型。实心菱形在持有对象的一端，空心三角指向基类，虚线表示调用或编译期依赖。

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
        make_vm()
    }
    class hvm {
        init_memory()
        make_cpu()
        destroy_cpu()
        close()
    }
    class hvmem["hvm::hvmem"] {
        acquire_managed()
        init_managed()
        borrow_mmu()
        close_managed()
        release_managed()
    }
    class view["hvm::memory_view"] {
        map()
        xlate()
        sync()
        pub()
    }
    class guestCPU["syle::vcpu"] {
        step_on()
    }
    class hvcpu {
        run_on()
        bind_pcpu()
        run_with_io()
        complete_io()
        inject_event()
    }
    class impl["detail::hvcpu_impl‹Backend›"] {
        run_impl()
        destroy()
    }
    vmm *-- hv : _hv
    vmm *-- vm : _vm
    hv ..> hvm : make_vm
    vm --> hvm : _domain
    vm *-- guestCPU : 软件 vCPU
    guestCPU --> hvcpu : 借用 _hw
    hvm *-- "1" hvmem : _mem
    hvm *-- "0..128" impl : 固定槽位
    hvcpu <|-- impl
    hv ..> impl : 原位构造
    hvm ..> view : 授予可撤销视图
    vmem *-- view : _mmu
```

`vmm` 管理对外可见的来宾生命周期。`hv` 保存宿主能力与工厂。[内核装配代码](../../krnl/hv_host_mach.cpp#L108) 提供 `hvm` 的存储，调用 `hv::make_vm` 取得二阶段页表槽位，再调用 `init_memory` 和 `attach_memory`。取得槽位时设 `hvmem_held`，挂接成功才设 `hvmem_ready`。

每个 [硬件 CPU 槽位](../hv/hvmem.cpp#L652) 固定占用同一地址空间的一份引用。工厂构造成功后，`hvm::make_cpu` 设置控制项，内核初始化复位寄存器，最后 [创建 VM 层的 vcpu](../../krnl/hv_host_mach.cpp#L490)。128 是 `hvm::kMaxCpus` 的容量上限。销毁时先解除 VM 层的挂接，再销毁硬件对象。

公开声明见 [hv.hpp](../../include/hv/hv.hpp)、[hvm.hpp](../../include/hv/hvm.hpp) 和 [hvcpu.hpp](../../include/hv/hvcpu.hpp)。`hvm::state_type`、CPU 成员管理和内存断点都在 [hvmem.cpp](../hv/hvmem.cpp#L302)。

## 2. Intel 后端如何执行一轮

```mermaid
classDiagram
    direction TB
    class impl["detail::hvcpu_impl‹vmx::backend›"]
    class backend["vmx::backend"] {
        cpu_run()
        open_native_pcpu()
        attach_nested()
    }
    class core["vmx::pcpu"] {
        open_native()
        load_vmcs()
        enter()
        read_exit()
        close_native()
    }
    class cpu["vmx::vcpu"] {
        bind()
        enter_once()
        consume_exit()
        drain_l2()
    }
    class nested["vcpu::nested_ctx"]
    class cpuLink["ept::cpu_link"]
    class permit["ept::run_permit"]
    class reader["ept::read_view"]
    class registry["ept::registry"]
    class ept["vmx::ept"]
    class mem["hvm::hvmem"]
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

[hv_backend](../hv/backend/hv_backend.hpp#L65) 是 C++20 concept。`Backend::cpu_state` 在 [VMX](../hv/vmx/vmx_backend.hpp#L20) 中就是 `vmx::vcpu`。[SVM](../hv/svm/svm_backend.cpp#L34) 可探测能力，但物理 CPU 启用、NPT 初始化与原生 VMRUN 路径尚未接通。

```mermaid
sequenceDiagram
    participant VM as vm
    participant SW as syle::vcpu
    participant D as hvm
    participant HW as hvcpu / impl
    participant V as vmx::vcpu
    participant P as vmx::pcpu
    VM->>D: 建立 hvm::turn
    alt 准入忙
        D-->>VM: busy → retry
    else 准入成功
        VM->>SW: step_on
        SW->>D: deliver_startup（如有 SIPI）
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

[hvm::turn](../hv/hvmem.cpp#L481) 覆盖 [vm::run](../vm/vm.cpp#L166) 内的同步退出处理，直到设备操作和 CPU 提交结束。[ept::run_permit](../hv/vmx/vcpu.cpp#L1695) 只覆盖硬件执行阶段。STOP 关闭后续准入，已获准的一轮可以完成。

## 3. VM-exit 交给谁

以下按 [VMX 退出](../hv/vmx/vcpu.cpp#L1664)、[通用 run_impl](../hv/backend/hv_backend.hpp#L772)、[软件 vCPU 分派](../vm/vcpu/vcpu.cpp#L593) 的先后顺序排列。

| 场景 | 处理路径 | 返回和边界 |
| --- | --- | --- |
| L1 执行 VMX 指令 | 已接入嵌套服务时，[consume_exit](../hv/vmx/vcpu_nested.cpp#L902) 调用 `handle_l1_instruction`。启动 L2 时根据逻辑 VMCS12 准备执行用的 VMCS02 | 成功消费后返回 `none`，VM 继续运行 |
| L2 退出 | [refill_ept02](../hv/vmx/vcpu_nested.cpp#L273) 可在当前许可内补映射。其余交给 [handle_l2_exit](../hv/vmx/vcpu_nested.cpp#L937)，可续定时器分片或反射给 L1 | 成功处理的 L2 I/O 不进入普通来宾设备总线 |
| 内存断点 | 启用断点的非嵌套 VMX 域在已发布视图的 4 KiB 对齐未映射区间设点。[observe_breakpoint](../hv/hvmem.cpp#L397) 验证 GPA 和最终数据访问类型 | 确认读写命中返回 `memory_breakpoint`，交上层停机处理。命中范围内语义不明返回 `hw_fault` |
| 普通标量 IN / OUT | [pio_retirement](../hv/hv.cpp#L19) 发出一次性 ID → [bus::pio_stage](../vm/bus.cpp#L226) → `complete_io` → 若已暂存则 `pio_finish` | 成功推进 RIP，IN 更新 RAX。干净拒绝释放 ID、保留 RIP，本轮返回 `fault`。设备故障或提交失败锁定故障 |
| 字符串 PIO | [step_on](../vm/vcpu/vcpu.cpp#L628) 处理 INS / OUTS、REP 计数、方向和来宾地址 | 不生成标量 ID。按元素处理并维护进度 |
| MMIO 或剩余 EPT 违规 | [dispatch_mmio_exit](../vm/vcpu/vcpu.cpp#L158) 解码并校验可模拟的访问，再调用 `bus::mmio_tx` | 提交成功返回 `cont`，失败返回 `fault`，致命错误锁定故障 |
| CPUID、MSR、HLT | [step_on](../vm/vcpu/vcpu.cpp#L796) 响应 CPUID、处理 MSR 或标记暂停 | HLT 返回 `halt`，三重故障返回 `stop` |
| 定向 INIT / SIPI | 写 x2APIC ICR 经 VM 回调进入 [route_ipi](../hv/hvmem.cpp#L581)。SIPI 向量暂存在目标槽位 | 目标 CPU 下轮由 `deliver_startup` 绑定并安装向量。等待 SIPI 时普通 IRQ 保留在软件侧 |

## 4. PCI 直通和回收

```mermaid
classDiagram
    direction LR
    class slot["krnl_hvdev_slot"]
    class hvdev {
        probe_bars()
        bind_iommu()
        quiesce()
        unbind_iommu()
        restore_cfg()
    }
    class pt_device {
        handle_bar_mmio()
        guest_msix
    }
    devmgr ..> slot : 分配回调
    slot *-- hvdev : 原位存储
    slot *-- pt_device : 来宾设备
    hvdev *-- pci_cfg_ops
    hvdev *-- iommu_ops
    pt_device ..> pt_host_cfg_ops : BAR 与中断回调
```

[devmgr](../vmm/devmgr.cpp#L190) 选择槽位，[内核](../../krnl/hv_host_pci_vtd.cpp#L594) 保存物理配置、探测 BAR、静默设备并建立 DMA 映射。[pt_device](../vm/devices/pt_device.cpp#L123) 在陷入路径上处理来宾 MSI-X 表影子，普通 BAR 访问通过注入的回调到宿主。[hvdev](../hv/hvdev.cpp#L596) 在 DMA 回滚未完成时保留记录，隔离期间拒绝新映射。

[krnl_bridge_release_all](../../krnl/hv_host_mach.cpp#L178) 按以下依赖回收。

1. 静默设备、撤销 PCI / DMA。此阶段失败立即返回。
2. 拆除软件 vCPU，再逐核排空活动 L2、清除 VMCS02、销毁硬件 CPU。失败时保留槽位与内存引用，停止推进。
3. 总线或块设备关闭失败会记错，独立的内存清理仍可继续。解除映射、关闭并分离 `vmem` 后，[hvm::close](../hv/hvmem.cpp#L811) 撤销视图、关闭并释放 Stage-2。仅在 `held` 和 `ready` 都清零后回收 RAM 授权。最后单独释放 VMCS02 背页，失败记录留待重试。

以上描述源码中的控制流，未据此推断宿主测试、QEMU 或真实硬件的运行结果。
