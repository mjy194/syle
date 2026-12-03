#ifndef syle_cpp20_classes_hpp
#define syle_cpp20_classes_hpp

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

/*
 * syle / hv_refactor / C++20 类定义草案
 * 基于 0fc0ccbdffe55a7cce78db4384554d367e5a4124，2026-12-02。
 *
 * 本文件定义目标类、数据类型、所有权与方法契约，不是已实现的后端。
 * 当前渐进实现见 cpp20.md；本目标草案不与生产 C++ 头一同包含。
 * 除 owner<T>/raw pool 的小型实现外，方法有声明无定义；不得声称可直接链接。
 * *_data 的前置声明是私有实现边界，后续实现可组合原有 C 状态结构。
 * 这些对象使用调用方提供的固定 raw slot pool，不假定存在普通内核 heap。
 * 仅使用基础模板、组合和非虚类。
 *
 * 命名约定：
 * - 核心对象用 vcpu / vmem / hvcpu / hvmem 等短名，多词名称用 snake_case。
 * - class / struct 的所有数据成员统一为 _name；函数、参数、枚举值不加前缀。
 * - cfg = config，req = request，insn = instruction，seq = sequence，gen = generation，
 *   dev = device，txn = transaction，resv = reservation，xlat = translation。
 * - cookie / epoch / nonce 各有含义；时间与容量保留 ns / hz / bytes / q48 后缀。
 *
 * 核心对象：
 *   vmm      管理 hv、稳定的 vm 对象、管理者身份与生命周期。
 *   vm       组合 vcpu / vmem / vdevs / vclock。
 *   hv       提供 hvcpu / hvmem，拥有物理 CPU 会话和参考时钟。
 *
 * 对象与 owner：
 * - hvcpu / hvmem 的实际对象不可复制、不可移动，先登记再申请硬件资源。
 * - owner<T> 只移动指针；try_close 成功才放弃外部所有权。
 * - 显式 close 成功后正常归还已关闭对象；析构对未关闭对象才走带原因的 retire。
 * - retire 不分配、不等待、不假定硬件已停止；正常路径漏关须有独立可检查计数。
 * - hv 持有全部未回收对象，包括 retired / failed / quarantined 记录。
 * - 回收要同时满足：外部 owner 已交回，硬件关闭完成，所有使用引用解除。
 * - vmm 直接持有稳定 vm；vm 的设备/回调仍在途时，整个 vm 都不能析构。
 * - vmm / hv 析构要求 shutdown 已成功；否则必须执行生产态 fail-stop，
 *   不能只写一个在 release 构建消失的 assert，也不能把 root 对象丢掉。
 *
 * V1 并发与运行限制：
 * - 一个管理协调者串行调用创建、映射、关闭、owner 操作和 reap。
 * - run/join 与控制侧 kick / quiesce 可并发，必须走后端同步协议。
 * - try_close/retire/reap 不与尚未返回的公开成员调用竞争。run 返回 pending
 *   后可归还 owner；其远端在途请求仍由稳定 record 持有，直到可安全回收。
 * - 每个 hvcpu 只有一个在途请求；一次 run 可在内部处理多个 Nested entry。
 * - hvcpu 使用固定 pcpu owner；同一 pcpu 可串行承载多个 hvcpu/VMCS。
 *   同时执行、VMCS选择、跨核邮箱与失效由 pcpu 协议排他，不能靠对象数量证明静止。
 * - BSP / AP 是配置差异，共用同一种 vcpu / hvcpu 类。
 * - 本地 Host 状态不安全时不能返回普通 C++ 控制流或依赖栈展开善后。
 * - caps 必须报告真实实现上限；本类图不代表已支持多 VM / 完整 VMX。
 */

namespace syle {

    using gpa = std::uint64_t;
    using pcpu_id = std::uint32_t;

    enum class status : std::uint8_t {
        ok,
        invalid,
        unsupported,
        no_mem,
        busy,
        bad_state,
        pending,
        failed,
        quarantined
    };

    struct timeout {
            std::uint64_t _ns{};  // 0 = 不等待；到期不证明执行或 DMA 已停止。
    };

    enum class lifecycle : std::uint8_t { empty, opening, ready, closing, closed, failed, quarantined };

    /* 常规控制操作：invalid / unsupported / no_mem / busy / bad_state
     * 表示请求未生效；no_mem 仅用于尚未分配或已完整回滚。
     * pending 表示已接受但未完成；只用于 run/join、停止和清理类操作。
     * failed / quarantined 可含部分效果，须保留精确进度和全部剩余依赖。
     * 普通 out 参数仅在 ok 时有效，失败不改写；工厂、copy_result 和带进展的
     * insn_result 另有契约。硬件部分写入失败不代表架构状态或外部 I/O 已回滚。
     */

    enum class mem_access : std::uint8_t { read = 1, write = 2, exec = 4 };

    [[nodiscard]] constexpr mem_access operator|(mem_access a, mem_access b) noexcept {
        return static_cast<mem_access>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
    }

    struct ram_id {
            std::uint64_t _mem_cookie{};  // 启动期全局唯一的 mem 身份，非零且不回绕。
            std::uint64_t _alloc{};       // 此 mem 内非零、不复用的分配序号。
    };

    struct vm_id {
            std::uint64_t _vmm_cookie{};
            std::uint64_t _gen{};
    };

    struct copy_result {
            status _code{};
            std::size_t _bytes_done{};  // 所有返回均有效；错误可能发生在已复制前缀后。
    };

    struct hv_caps {
            bool _parallel_cpus{};
            bool _nested_vmx{};
            bool _tsc_scaling{};
            bool _single_step{};
            bool _xsave_state{};
            bool _event_recovery{};
            bool _dma{};
            std::uint32_t _max_vms{};
            std::uint32_t _max_cpus_per_vm{};
            std::uint32_t _max_gpa_bits{};
            std::uint32_t _page_size{4096};
            std::uint32_t _max_xsave_bytes{};
            std::uint32_t _nested_profile{};
    };

    struct hv_cfg {
            std::span<const pcpu_id> _allowed_cpus{};
            std::uint32_t _vm_limit{1};
            // open 必须复制此列表，不保存调用方 span。
    };

    struct hvmem_cfg {
            std::uint64_t _ram_limit_bytes{};
    };

    struct hvmem_info {
            lifecycle _phase{};
            std::uint64_t _ram_bytes{};
            std::uint64_t _mapped_bytes{};
            std::uint64_t _ctrl_bytes{};
    };

    enum class guest_level : std::uint8_t { l1 = 1, l2 = 2 };

    struct hvcpu_cfg {
            std::uint32_t _vcpu_id{};
            pcpu_id _pcpu_id{};
            bool _nested_vmx{};
            bool _xsave_state{};
            bool _single_step{};
            std::uint32_t _nested_profile{};
    };

    enum class hvcpu_state : std::uint8_t { paused, idle, running, stopping, failed, closing, closed, quarantined };

    struct hvcpu_info {
            hvcpu_state _state{};
            pcpu_id _pcpu_id{};
            std::uint64_t _seq{};
            bool _guest_state_valid{};
    };

    struct x86_regs {
            std::uint64_t _rax{}, _rbx{}, _rcx{}, _rdx{}, _rsi{}, _rdi{}, _rbp{}, _rsp{};
            std::uint64_t _r8{}, _r9{}, _r10{}, _r11{}, _r12{}, _r13{}, _r14{}, _r15{};
            std::uint64_t _rip{}, _rflags{};
    };

    struct x86_seg {
            std::uint64_t _base{};
            std::uint32_t _limit{};
            std::uint16_t _selector{};
            std::uint16_t _attrs{};  // x86 descriptor 属性，不是 VMCS encoding。
            bool _unusable{};
    };

    struct x86_table {
            std::uint64_t _base{};
            std::uint16_t _limit{};
    };
    enum class x86_activity : std::uint8_t { active, halted, shutdown, wait_sipi };

    struct x86_state {
            x86_regs _regs{};
            x86_seg _cs{}, _ss{}, _ds{}, _es{}, _fs{}, _gs{}, _tr{}, _ldtr{};
            x86_table _gdtr{}, _idtr{};
            std::uint64_t _cr0{}, _cr2{}, _cr3{}, _cr4{}, _cr8{}, _xcr0{};
            std::uint64_t _efer{}, _pat{};
            std::uint64_t _dr0{}, _dr1{}, _dr2{}, _dr3{}, _dr6{}, _dr7{};
            x86_activity _activity{};
            bool _blocked_by_sti{}, _blocked_by_mov_ss{}, _blocked_by_nmi{};
            std::uint64_t _pending_debug{};
    };

    enum class state_group : std::uint32_t { regs = 1, segments = 2, control = 4, debug = 8, activity = 16, all = 31 };

    [[nodiscard]] constexpr state_group operator|(state_group a, state_group b) noexcept {
        return static_cast<state_group>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
    }

    struct x86_cpuid {
            std::uint32_t _eax{}, _ebx{}, _ecx{}, _edx{};
    };

    struct x86_traps {
            std::uint32_t _exceptions{};
            bool _ctrl_regs{}, _debug_regs{};
    };

    enum class event_kind : std::uint8_t { irq, nmi, exception, software_interrupt, software_exception };
    enum class event_target : std::uint8_t { machine_input, at_l1, at_l2 };

    struct x86_event {
            std::uint64_t _cookie{};
            event_kind _kind{};
            event_target _target{};
            std::uint8_t _vector{};
            bool _has_error_code{};
            std::uint32_t _error_code{};
            std::uint8_t _insn_len{};
    };

    enum class event_outcome : std::uint8_t { none, not_injected, accepted, in_delivery, unknown };

    struct event_receipt {
            std::uint64_t _cookie{};
            std::uint64_t _submitted_seq{};
            event_outcome _outcome{};
    };

    enum class exit_kind : std::uint8_t { io, mem, cpuid, msr, halt, exception, hypercall, debug, event_window, arch };

    struct io_exit {
            std::uint16_t _port{};
            std::uint8_t _width{};
            bool _write{}, _string{}, _repeat{};
    };

    struct mem_exit {
            gpa _addr{};
            mem_access _access{};
    };

    struct cpuid_exit {
            std::uint32_t _leaf{}, _subleaf{};
    };

    struct msr_exit {
            std::uint32_t _index{};
            bool _write{};
            std::uint64_t _value{};
    };

    struct exception_exit {
            std::uint8_t _vector{};
            bool _has_error_code{};
            std::uint32_t _error_code{};
    };

    struct arch_exit {
            std::uint32_t _reason{};
            std::uint64_t _qual{};
    };

    struct vm_exit {
            exit_kind _kind{};
            guest_level _level{guest_level::l1};
            std::uint64_t _rip{};
            bool _insn_len_valid{};
            std::uint8_t _insn_len{};
            // 简单的带标签值对象；只有 kind 对应成员有效。可在实现期收紧成 union。
            io_exit _io{};
            mem_exit _mem{};  // 永远是本 hvmem 的外层 GPA，不是未解析的 L2 GPA。
            cpuid_exit _cpuid{};
            msr_exit _msr{};
            exception_exit _exception{};
            arch_exit _arch{};
    };

    enum class xlat_kind : std::uint8_t { ram, mem_exit, exception, nested_exit };

    struct xlat_result {
            xlat_kind _kind{};
            gpa _addr{};
            std::uint64_t _contiguous_bytes{};
            std::uint64_t _fault_linear{};
            exception_exit _exception{};
    };

    enum class run_stop : std::uint8_t { exit, kicked, budget, failed };
    enum class run_progress : std::uint8_t { no_entry, entered, unknown };
    enum class entry_outcome : std::uint8_t {
        not_attempted,
        vmexit,
        vmfail_invalid,
        vmfail_valid,
        failed_entry_exit,
        unknown
    };

    struct run_req {
            bool _has_event{};
            x86_event _event{};
            bool _irq_window{}, _nmi_window{}, _single_step{};
            std::uint64_t _budget_ns{};  // Guest 运行预算，和等待报告的 timeout 分开。
    };

    struct run_result {
            std::uint64_t _seq{};
            run_stop _stop{};
            run_progress _progress{};  // 整个 run 的事实，不等于最后一次 VM-entry 的结果。
            entry_outcome _last_entry{};
            bool _host_safe{};
            bool _guest_state_valid{};
            bool _has_exit{};
            vm_exit _exit{};
            event_receipt _event{};
            bool _has_insn_error{};
            std::uint32_t _insn_error{};
            bool _has_entry_failure{};
            std::uint32_t _entry_failure_reason{};
            bool _has_entry_qual{};
            std::uint64_t _entry_failure_qual{};
    };

    struct clock_sample {
            std::uint64_t _time_ns{}, _host_tsc{}, _uncertainty_ns{}, _epoch{};
            std::uint64_t _host_tsc_hz{};  // 本 epoch 有效的频率标定；无法提供则不能承诺变换。
            pcpu_id _pcpu_id{};
            // time_ns 为 HV 共同时钟域，epoch 为全域校准代次，不是各 CPU 私有代次。
            // 样本含本 CPU 的 TSC 原点/频率；换 epoch 后旧变换失效，须拒绝或重新锚定。
    };

    struct tsc_transform {
            std::uint64_t _clock_epoch{};
            std::uint64_t _mul_q48{};
            std::uint64_t _offset{};
    };

    // ----------------------- 单条模拟指令的提交边界 --------------------------

    enum class insn_policy : std::uint8_t { quiet };
    enum class insn_progress : std::uint8_t { not_committed, committed, partial, unknown };

    struct insn_plan {
            std::uint64_t _run_seq{};
            guest_level _level{guest_level::l1};
            std::uint64_t _expected_rip{}, _next_rip{};
            insn_policy _policy{insn_policy::quiet};
            std::uint32_t _gpr_mask{};  // bits 0..15 = rax/rbx/rcx/rdx/rsi/rdi/rbp/rsp/r8..r15。
    };

    struct insn_ticket {
            std::uint64_t _cpu_cookie{}, _run_seq{}, _state_gen{}, _nonce{};
            guest_level _level{guest_level::l1};
            // 这是不拥有资源的值；HV 对照内部 slot 验证全部身份，不能靠调用者伪造证明。
    };

    struct insn_values {
            std::uint64_t _gpr[16]{};  // 只提交 prepare 时固定的 mask；不允许夹带 RIP/RFLAGS。
    };

    struct insn_result {
            status _code{};
            insn_progress _progress{};
            // 所有返回均有效。committed 仅证明本次架构退休完成，不证明设备状态已发布。
            // not_committed 也不证明既往尝试或外部 I/O 没有副作用；不能据此重播指令。
    };

    enum class insn_phase : std::uint8_t { empty, prepared, committing, retired, completed, cancelled, poisoned };

    enum class dev_effects : std::uint8_t { none, staged_only, externally_visible, uncertain };

    // -------------------- 有界对象存储与退役诊断 -----------------------------

    enum class pool_kind : std::uint8_t {
        vm,
        vcpu,
        hvcpu,
        hvmem,
        pcpu,
        ram_pages,
        mem_region,
        cpu_arch,
        nested,
        ept,
        ram_metadata,
        dma,
        refclock,
        lapic,
        devs,
        insn,
        mem_coord
    };

    struct pool_desc {
            pool_kind _kind{};
            std::span<std::byte> _bytes{};
            std::span<std::uint64_t> _used_bitmap{};
            std::size_t *_peak{};  // 指向 raw pool 自有的零初始化计数存储。
            std::size_t _slot_bytes{}, _slot_alignment{}, _capacity{};
    };

    struct pool_info {
            std::size_t _capacity{}, _used{}, _peak{};
    };

    enum class defer_reason : std::uint8_t { construction_rollback, explicit_defer };
    enum class retire_reason : std::uint8_t {
        construction_rollback,
        close_incomplete,
        explicit_defer,
        abandoned_owner
    };

    struct retire_note {
            retire_reason _reason{retire_reason::abandoned_owner};
            bool _close_attempted{};
            status _last_close_status{status::ok};
            std::uint32_t _phase_at_retire{};  // 由实际资源 record 填入，结合 pool_kind 解码。
    };

    struct cleanup_info {
            std::uint64_t _closed_releases{}, _construction_rollbacks{}, _incomplete_closes{};
            std::uint64_t _explicit_deferrals{}, _abandoned_owners{};
            std::uint64_t _retired_live{}, _retired_peak{};
    };

    struct pci_dev {
            std::uint16_t _seg{};
            std::uint8_t _bus{}, _dev{}, _fn{};
    };

    struct dma_range {
            std::uint64_t _iova{};
            ram_id _ram{};
            std::uint64_t _offset{}, _bytes{};
            mem_access _access{};  // 仅 read / write，按设备访问方向。
    };

    struct dma_limits {
            std::uint64_t _iova_limit_exclusive{}, _range_alignment{};
            bool _seg_zero_only{};
    };
    enum class dma_state : std::uint8_t { none, attached, closing, failed, quarantined };

    class hv;
    class hvcpu;
    class hvmem;
    class vmm;
    class vm;
    class vcpu;
    class vmem;
    class vdevs;
    class obj_pools;

    /* 宿主边界另行实现：host_ops 封装现有 allocator/AP/DMA/clock/log。
     * hv_ops 是唯一 Native / Mock 切换点，可沿用小型 ops 表，无需虚继承。
     * 两者及其 ctx 的寿命必须覆盖 vmm/hv、retired 记录和所有迟到响应。
     * io_res 是宿主服务授予的 MMIO 资源，不能由 VM 用裸 HPA 伪造。
     */
    struct host_ops;
    struct hv_ops;
    class io_res;

    /* 固定池控制器，只借用 caller 提供的永久 raw storage / bitmap / 描述表。
     * controller 与所有 buffer 都必须比 vmm/hv 和迟到请求长寿；通常由 boot 建立。
     * 不使用 malloc/global new，不扩容，不隐式把多页 PMM allocation 当连续内存。
     * 只由管理协调者操作；各池大小/对齐/不重叠、bitmap容量在 open 时统一校验。
     */
    class obj_pools final {
        public:
            explicit obj_pools(std::span<const pool_desc>) noexcept;
            ~obj_pools() noexcept;  // 所有对象已结束寿命且归还槽后才可销毁。
            obj_pools(const obj_pools &) = delete;
            obj_pools &operator=(const obj_pools &) = delete;
            obj_pools(obj_pools &&) = delete;
            obj_pools &operator=(obj_pools &&) = delete;
            [[nodiscard]] status validate() const noexcept;
            [[nodiscard]] status query(pool_kind, pool_info &) const noexcept;

        private:
            friend class hv;
            friend class vmm;
            // reserve 仅保留槽，不构造 T。factory placement 构造 -> 登记 -> open 硬件。
            [[nodiscard]] status reserve(pool_kind, std::size_t bytes, std::size_t alignment, void *&out) noexcept;
            void release(pool_kind, void *) noexcept;  // 已析构、已无硬件/借用引用才允许调用。
            std::span<const pool_desc> _pools;
    };

    template <class obj_t>
    class owner final {
        public:
            constexpr owner() noexcept = default;

            ~owner() noexcept {
                relinquish(_note);
            }

            owner(const owner &) = delete;
            owner &operator=(const owner &) = delete;

            owner(owner &&other) noexcept : _obj(other._obj), _note(other._note) {
                other._obj = nullptr;
            }

            owner &operator=(owner &&) = delete;  // 不隐式覆盖一个尚未关闭的 owner。

            [[nodiscard]] explicit operator bool() const noexcept {
                return _obj != nullptr;
            }

            [[nodiscard]] obj_t *get() const noexcept {
                return _obj;
            }

            [[nodiscard]] obj_t *operator->() const noexcept {
                return _obj;
            }

            [[nodiscard]] status try_close(timeout wait) noexcept {
                if (_obj == nullptr)
                    return status::ok;
                _note._close_attempted = true;
                const status result = _obj->try_close(wait);
                _note._last_close_status = result;
                if (result == status::pending || result == status::failed || result == status::quarantined)
                    _note._reason = retire_reason::close_incomplete;
                // busy/invalid 等未启动关闭，保留原原因，不能借一次无效尝试掩盖漏关。
                if (result == status::ok)
                    relinquish(_note);
                return result;
            }

            // 只有明确的构建回滚或委托清理才调用；不能用它掩盖正常路径漏关。
            void defer_cleanup(defer_reason reason) noexcept {
                retire_note note = _note;
                note._reason = reason == defer_reason::construction_rollback ? retire_reason::construction_rollback
                                                                             : retire_reason::explicit_defer;
                relinquish(note);
            }

        private:
            friend class hv;
            // 工厂只向空 owner 发布已登记的稳定对象；不存在公开 release/reset。
            obj_t *_obj{};
            // 工厂部分失败时设为 construction_rollback；成功创建默认 abandoned_owner。
            retire_note _note{};

            void relinquish(retire_note note) noexcept {
                if (_obj == nullptr)
                    return;
                obj_t *const previous = _obj;
                _obj = nullptr;
                if (previous->closed_for_release())
                    previous->release_closed();
                else
                    previous->retire(note);
            }
    };

    namespace detail {

        // 这里只存原始字节和全零 bitmap，不在静态初始化阶段创建 obj_t 对象。
        template <class obj_t, std::size_t capacity>
        struct raw_pool {
                static_assert(capacity > 0);
                alignas(obj_t) std::byte _bytes[sizeof(obj_t) * capacity];
                std::uint64_t _used_bitmap[(capacity + 63) / 64];
                std::size_t _peak;
        };

        /* 在类型完整的实现文件里实例化，例如：
         *   constinit raw_pool<hvcpu, configured_cpu_count> cpu_pool{};
         * 非零对象初值在 placement construction 时写入，不能静态构造大型 T[]。
         * constinit 只约束初始化时机；全零字节 + 目标编译器/链接脚本核验才保证 BSS。
         * raw pool 无全局 T 析构；禁止对活着的 C++ 对象整块 memset。
         */

        /* 这些 *_data 是迁移期组合旧 C 状态的私有聚合，绝不是外部借用。
         * 持有类负责稳定分配、逐步清理与最终销毁。构造时不得发布栈地址。
         */
        struct pcpu_data;
        struct refclock_data;
        struct cpu_arch_data;
        struct nested_data;
        struct ept_data;
        struct ram_data;
        struct dma_data;
        struct lapic_data;
        struct dev_data;
        struct mem_region;
        struct mem_coord_data;

        struct dev_guard {
                bool _busy{}, _failed{};  // 仅同步重入/失败检测，不能代替跨CPU设备互斥。
                std::uint64_t _nonce{};
        };

        struct dev_txn {
                vcpu *_cpu{};
                std::uint64_t _run_seq{};
                guest_level _level{guest_level::l1};
                dev_guard *_guard{};  // 借用稳定的外围guard，不能放入staged副本。
                insn_ticket _ticket{};
                insn_values _values{};
                dev_effects _effects{};
                insn_phase _phase{};
                void *_staged_state{};  // 借用dev_data拥有的固定staging槽。
                bool _published{};
                // stable slot由vdevs持有，不能把本结构/guard放到跨yield的调用者栈上。
        };

        enum class cache_type : std::uint8_t { uc = 0, wt = 4, wb = 6 };
        struct mem_update;
        struct root_id;

        // HV 独占协调器；普通 refill 仍保持每 owner CPU 单写，不使用一把全局执行大锁。
        class mem_coord final {
            public:
                mem_coord(const mem_coord &) = delete;
                mem_coord &operator=(const mem_coord &) = delete;
                mem_coord(mem_coord &&) = delete;
                mem_coord &operator=(mem_coord &&) = delete;

            private:
                friend class ::syle::hv;
                explicit mem_coord(hv &) noexcept;
                ~mem_coord() noexcept;
                [[nodiscard]] status open() noexcept;
                [[nodiscard]] status update(hvmem &, const mem_update &, timeout) noexcept;
                [[nodiscard]] status change_type(hvmem &, ram_id, std::uint64_t page_offset, cache_type,
                                                 timeout) noexcept;
                [[nodiscard]] status authorize_entry(hvcpu &, const root_id &) noexcept;
                [[nodiscard]] status authorize_free(hvmem &, ram_id) noexcept;
                [[nodiscard]] status drain(timeout) noexcept;
                [[nodiscard]] status try_close(timeout) noexcept;
                hv &_hv;
                // 固定池拥有：共享目录、稳定 operation/ticket、各阶段记录、完整 root identity、
                // consumer集合、每根历史INVEPT CPU集合、host INVLPG/WBINVD集合、收据与poison。
                // 三组CPU不能互相替代；参与集由HV/host契约推导，不信任调用者给的lane mask。
                mem_coord_data *_data{};
        };

        /* mem_coord 的强制契约：
         * 1. 普通 map/protect/unmap、tracked source write、A/D maintenance、cache type
         *    转换和 lease 回收使用同一个共享目录/准入框架，但各自保留独立状态机。
         * 2. entry consumer、每根历史 INVEPT CPU、host alias TLB/cache CPU 是三组集合。
         *    inventory 覆盖 inactive/spare/retained EPT02、真实 VMCS、host copy/设备借用。
         *    不能从当前 vCPU 列表推导“所有核”；无法证明覆盖范围就拒绝准入。
         *    每根发布前登记完整身份；构建/选择/refill/退休都使用同一准入框架。冻结要
         *    处理未完成candidate、gen0 root、持久refill登记和durable退休收据，不能漏项。
         * 3. 每次实际 entry（包括内部 L2 resume）与准入关闭原子化，不能 check 后留空隙。
         *    排空 whole operation、active updater 与长期 source/catalog pin 分别处理；
         *    不能要求用于保活的持久 pin 先归零，或拿 pin/heartbeat 当作执行已停止证明。
         * 4. cache type 转换：关新 entry/refill/host access 并停止真实消费者 -> 排空已准入
         *    whole operation（updater gate仍开）-> 关闭updater并drain active updater
         *    -> 固定 inventory -> 撤所有 Guest alias + 每根历史 INVEPT -> host PTE nonpresent + 各参与核
         *    INVLPG/WBINVD -> 新 host type + 各核 INVLPG/WBINVD -> 复核并发布 Guest alias
         *    + 各根 INVEPT -> 完成全部 receipts/stamps。最后再由明确的策略恢复准入。
         *    不擅改 PAT/MTRR；具体类型/别名/CPU范围须由后端 profile 明确支持。
         *    只接受审计通过的专用独占数据页，保持ownership/alias/MTRR/PAT证明有效，
         *    排除DMA及不可冻结访问；普通代码/页表/未证明用途的RAM页不能自动获准转换。
         * 5. source lifetime/generation、cache generation、type epoch、entry stamp、root
         *    allocation lifetime、operation nonce 分别保留；ACK须绑定实际CPU/阶段/身份。
         * 6. 短锁只保护目录校验/准入/登记。分配、source callback、原子页表操作、VMCS、
         *    IPI等待、INVEPT/WBINVD 在锁外执行，随后带稳定 ticket 回锁验证并登记收据。
         *    禁止回调递归进入 maintenance/public map，私有 root 仍由 owner CPU 单写。
         * 7. 超时/不确定结果保留整个事务依赖；不能猜测回滚成功、继续 entry 或回收页。
         *    caller输入先复制进已预留的稳定记录，任何超时后都不借调用方栈。
         * 8. N31B只证明有界双CPU/共享EPT转换，N42A/其他profile有各自验证范围。
         *    未实现对应profile的 live retype/backing release 一律 unsupported/保留。
         *    backing release授权不是瞬时refcount查询：授权时关闭该backing新准入，保持
         *    至实际释放完成。部分free失败仍保留门禁和进度，不能重新map/复用。
         */

        // 每个逻辑宿主 CPU 一份：VMXON/宿主快照/AP mailbox，不拥有某个 VM 的 VMCS。
        class pcpu final {
            public:
                pcpu(const pcpu &) = delete;
                pcpu &operator=(const pcpu &) = delete;
                pcpu(pcpu &&) = delete;
                pcpu &operator=(pcpu &&) = delete;

            private:
                friend class ::syle::hv;
                friend class ::syle::hvcpu;
                friend class mem_coord;
                pcpu(hv &, pcpu_id) noexcept;
                ~pcpu() noexcept;  // 仅完整关闭后可销毁。
                [[nodiscard]] status open() noexcept;
                // 一次实际执行期间排他占用；存活 hvcpu 的绑定本身不独占整个物理核。
                [[nodiscard]] status claim(hvcpu &) noexcept;
                [[nodiscard]] status submit(hvcpu &) noexcept;
                [[nodiscard]] status req_exit(hvcpu &) noexcept;
                [[nodiscard]] status release(hvcpu &, timeout) noexcept;
                [[nodiscard]] status try_close(timeout) noexcept;

                hv &_hv;
                pcpu_id _id{};
                pcpu_data *_data{};     // 拥有；包含原 firmware_cpu_session / fmp_cpu。
                hvcpu *_claimed_cpu{};  // 借用；release 成功后清除。
                pcpu *_next{};          // hv 的拥有链表。
                lifecycle _phase{};
        };

        class refclock final {
            public:
                refclock(const refclock &) = delete;
                refclock &operator=(const refclock &) = delete;
                refclock(refclock &&) = delete;
                refclock &operator=(refclock &&) = delete;

            private:
                friend class ::syle::hv;
                explicit refclock(hv &) noexcept;
                ~refclock() noexcept;
                [[nodiscard]] status open() noexcept;
                [[nodiscard]] status sample(pcpu_id, clock_sample &) noexcept;
                [[nodiscard]] status try_close(timeout) noexcept;
                hv &_hv;
                refclock_data *_data{};  // 拥有参考页、epoch/sequence/单调性状态。
        };

        // 对象本身有固定地址；页数组不要求对应连续 HPA。
        class ram_pages final {
            public:
                ram_pages(const ram_pages &) = delete;
                ram_pages &operator=(const ram_pages &) = delete;
                ram_pages(ram_pages &&) = delete;
                ram_pages &operator=(ram_pages &&) = delete;

            private:
                friend class ::syle::hvmem;
                friend class ept_root;
                friend class dma_bind;
                friend class mem_coord;
                ram_pages(hvmem &, ram_id) noexcept;
                ~ram_pages() noexcept;
                [[nodiscard]] status allocate(std::uint64_t bytes) noexcept;
                [[nodiscard]] status try_release() noexcept;
                hvmem &_mem;
                ram_id _id{};
                ram_data *_data{};  // 拥有每个 HPA、释放进度与 mapping/nested/DMA/请求引用。
                ram_pages *_next{};
                std::uint64_t _bytes{};
                lifecycle _phase{};
        };

        class ept_root final {
            public:
                ept_root(const ept_root &) = delete;
                ept_root &operator=(const ept_root &) = delete;
                ept_root(ept_root &&) = delete;
                ept_root &operator=(ept_root &&) = delete;

            private:
                friend class ::syle::hvmem;
                friend class nested;
                friend class mem_coord;
                explicit ept_root(hvmem &) noexcept;
                ~ept_root() noexcept;
                [[nodiscard]] status open() noexcept;
                [[nodiscard]] status map(gpa, ram_pages &, std::uint64_t offset, std::uint64_t bytes,
                                         mem_access) noexcept;
                [[nodiscard]] status map_io(gpa, io_res &, std::uint64_t offset, std::uint64_t bytes,
                                            mem_access) noexcept;
                [[nodiscard]] status unmap(gpa, std::uint64_t bytes) noexcept;
                [[nodiscard]] status protect(gpa, std::uint64_t bytes, mem_access) noexcept;
                // 只是协调器的一项局部阶段，不能单独当作全域失效完成。
                [[nodiscard]] status invalidate_local(timeout) noexcept;
                [[nodiscard]] status try_close(timeout) noexcept;
                hvmem &_mem;
                // 拥有 EPT 控制页、映射记录、历史 CPU 使用集、失效 ACK 与失败阶段。
                ept_data *_data{};
        };

        class dma_bind final {
            public:
                dma_bind(const dma_bind &) = delete;
                dma_bind &operator=(const dma_bind &) = delete;
                dma_bind(dma_bind &&) = delete;
                dma_bind &operator=(dma_bind &&) = delete;

            private:
                friend class ::syle::hvmem;
                explicit dma_bind(hvmem &) noexcept;
                ~dma_bind() noexcept;
                [[nodiscard]] status attach(std::span<const pci_dev>, std::span<const dma_range>) noexcept;
                [[nodiscard]] status detach(timeout) noexcept;
                [[nodiscard]] dma_state state() const noexcept;
                hvmem &_mem;
                // 拥有配置副本、设备服务引用、RAM pin、硬件发布/关闭阶段。
                // 没有设备已停止的可靠凭据时，retired 也不能解除映射或丢掉 pin。
                // detach/reap 查询所持服务，校验凭据属于当前 assignment，且持续禁止重启。
                dma_data *_data{};
        };

        // L1 VMX 指令语义、VMCS12/01/02、EPT12/02 与 Nested 事件路由全部在 HV。
        class nested final {
            public:
                nested(const nested &) = delete;
                nested &operator=(const nested &) = delete;
                nested(nested &&) = delete;
                nested &operator=(nested &&) = delete;

            private:
                friend class ::syle::hvcpu;
                friend class ::syle::hvmem;
                friend class mem_coord;
                explicit nested(hvcpu &) noexcept;
                ~nested() noexcept;
                [[nodiscard]] status open(std::uint32_t profile) noexcept;
                [[nodiscard]] status handle_exit(const arch_exit &, bool &handled) noexcept;
                [[nodiscard]] status translate(guest_level, std::uint64_t linear, mem_access, xlat_result &) noexcept;
                [[nodiscard]] status invalidate_local(gpa, std::uint64_t bytes) noexcept;
                [[nodiscard]] status try_close(timeout) noexcept;
                hvcpu &_cpu;
                // 拥有 nested_l1_context、VMCS02/EPT02 集合、派生 pin 与待反射退出。
                nested_data *_data{};
        };

        struct run_slot {
                run_req _req{};
                run_result _result{};
                std::uint64_t _seq{};
                // request / result 使用发布-获取同步；这两个原子并不替代完整提交协议。
                std::atomic<std::uint64_t> _published_seq{0};
                std::atomic<std::uint64_t> _completed_seq{0};
                bool _result_collected{};  // 仅管理协调者访问。
        };

        struct insn_slot {
                insn_ticket _ticket{};
                insn_plan _plan{};
                insn_values _values{};
                insn_phase _phase{};
                insn_result _result{};
                // 由 HV 捕获，不接受 VM 提供这些位的“证明”。完整 debug/event 证据保存在 arch 中。
                std::uint64_t _captured_rflags{}, _captured_blocking{};
                std::uint32_t _completed_writes{};
                bool _hw_outcome_unknown{};
                std::atomic<bool> _poisoned{false};  // 设备adapter置failed时须同步poison本slot。
        };

    }  // namespace detail

    class hv final {
        public:
            hv(host_ops &, const hv_ops &, obj_pools &) noexcept;
            ~hv() noexcept;  // 要求 shutdown 成功或从未打开；否则生产态 fail-stop。
            hv(const hv &) = delete;
            hv &operator=(const hv &) = delete;
            hv(hv &&) = delete;
            hv &operator=(hv &&) = delete;

            [[nodiscard]] status open(const hv_cfg &) noexcept;
            [[nodiscard]] status caps(hv_caps &) const noexcept;
            [[nodiscard]] status get_dma_limits(dma_limits &) const noexcept;

            /* out 必须为空。先登记 record，再做硬件初始化。
             * 失败若留下资源，out 仍可非空，仅供 query / try_close / 析构退役。
             * 任何未交给 out 的部分 record 也必须已在 hv 中 retired，不能失联。
             */
            [[nodiscard]] status create_mem(const hvmem_cfg &, owner<hvmem> &out) noexcept;
            [[nodiscard]] status create_cpu(hvmem &, const hvcpu_cfg &, owner<hvcpu> &out) noexcept;

            [[nodiscard]] status sample_clock(const hvcpu &, clock_sample &) noexcept;
            [[nodiscard]] cleanup_info cleanup_stats() const noexcept;
            [[nodiscard]] status reap(timeout) noexcept;
            // shutdown 拒绝仍有外部 owner 的资源，推进所有 retired 清理，再停 VMXON。
            // pending / failed / quarantined 均保留整个 hv，不允许 root 析构。
            [[nodiscard]] status shutdown(timeout) noexcept;

        private:
            friend class hvcpu;
            friend class hvmem;
            friend class detail::pcpu;
            friend class detail::refclock;
            friend class detail::ram_pages;
            friend class detail::ept_root;
            friend class detail::dma_bind;
            friend class detail::nested;
            friend class detail::mem_coord;
            void collect_closed() noexcept;
            [[nodiscard]] status reserve_slot(pool_kind, std::size_t bytes, std::size_t alignment, void *&out) noexcept;
            void release_slot(pool_kind, void *) noexcept;
            // 所有跨对象映射/typed source/cache 变更经此进入唯一协调器。
            [[nodiscard]] status update_mem(hvmem &, const detail::mem_update &, timeout) noexcept;
            [[nodiscard]] status change_cache_type(hvmem &, ram_id, std::uint64_t page_offset, detail::cache_type,
                                                   timeout) noexcept;
            [[nodiscard]] status authorize_entry(hvcpu &, const detail::root_id &) noexcept;
            [[nodiscard]] status authorize_free(hvmem &, ram_id) noexcept;
            void note_retire(pool_kind, std::uint64_t identity, retire_note) noexcept;

            host_ops &_host;           // 借用，寿命覆盖全部资源和迟到回调。
            const hv_ops &_ops;        // 借用，Native / Mock 唯一实现切换点。
            obj_pools &_pools;         // 借用固定对象池；PMM 只提供实际物理页。
            detail::mem_coord _coord;  // 拥有全域准入、事务、历史与硬件收据。
            detail::refclock _clock;   // 拥有，不随某台 vm 关闭。
            detail::pcpu *_pcpus{};    // 拥有稳定对象链表；VMXON 为 hv 寿命。
            hvcpu *_cpus{};            // 拥有全部 CPU record，包括 retired。
            hvmem *_mems{};            // 拥有全部 mem record，包括 retired。
            hv_caps _caps{};
            cleanup_info _cleanup{};  // 持久计数；reap 成功不能抹掉曾经漏关的证据。
            lifecycle _phase{};
            // 先 drain/关所有 CPU、mem 和协调事务，再关闭 host CPU/参考时钟。
            // 正常 release 不进入异常退役表；漏关先安全保留再写固定诊断，不调用重入日志。
    };

    class hvmem final {
        public:
            hvmem(const hvmem &) = delete;
            hvmem &operator=(const hvmem &) = delete;
            hvmem(hvmem &&) = delete;
            hvmem &operator=(hvmem &&) = delete;

            [[nodiscard]] status query(hvmem_info &) const noexcept;
            [[nodiscard]] status alloc(std::uint64_t bytes, ram_id &out) noexcept;
            [[nodiscard]] status free(ram_id) noexcept;
            [[nodiscard]] status map(gpa, ram_id, std::uint64_t offset, std::uint64_t bytes, mem_access) noexcept;
            [[nodiscard]] status unmap(gpa, std::uint64_t bytes) noexcept;
            [[nodiscard]] status protect(gpa, std::uint64_t bytes, mem_access) noexcept;
            [[nodiscard]] status map_io(gpa, io_res &, std::uint64_t offset, std::uint64_t bytes, mem_access) noexcept;
            [[nodiscard]] copy_result read(gpa, std::span<std::byte> output) noexcept;
            [[nodiscard]] copy_result write(gpa, std::span<const std::byte> input) noexcept;

            [[nodiscard]] status attach_dma(std::span<const pci_dev>, std::span<const dma_range>) noexcept;
            [[nodiscard]] dma_state query_dma() const noexcept;
            [[nodiscard]] status detach_dma(timeout) noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;

            /* alloc：4096 对齐、零填充、WB backing，HPA 无需连续。失败部分页仍归 mem。
             * free：所有 mapping/nested/DMA/在途引用均为零，且 HV 协调器确认 typed
             *       source/updater/catalog/root 历史全部完成、host alias 恢复 allocator
             *       可接收的 WB，且 profile 实现 backing release，才允许释放。
             *       UC 下 root retired 不代表 backing 可释放；成功才使 id 失效。
             *       失败 id 不变、保留剩余页；已开始释放的 RAM 禁止重新 map。
             * map：校验 ram_id 的 mem 身份、序号、边界、对齐和重叠，不跨 VM 共享。
             * 映射变化：关联 CPU 已 quiesce、没有 in-flight，且 V1 没有 DMA assignment。
             *           ok 包含所有必要 CPU/Nested 失效；发布失败关闭整个 mem 的准入。
             *           实际统一经 _hv.update_mem，不在 mem/nested 间递归协调。
             * map_io：取得宿主资源独立引用，保留至硬件/派生引用解除，不能借裸 HPA。
             * read/write：受检 RAM 复制，拒绝 MMIO；不保证运行 Guest 的一致快照，
             *             也不保证任意指令大小的原子性。写 tracked 控制页须协调失效。
             * DMA：复制全部输入，VMM/设备服务先停止并持续禁止设备 DMA；失败保留 pin。
             * try_close：调用方先关闭所有关联 CPU、排空访问、detach DMA；无副作用预检
             *            不满足则返回 busy。检查通过才开始批量撤销映射、释放全部 RAM。
             *            一旦开始关闭，ram_id 仅作诊断，不再供普通访问；未完成只返回
             *            pending/failed/quarantined，不能修改一部分后伪报未生效的 busy。
             */

        private:
            friend class hv;
            friend class hvcpu;
            friend class owner<hvmem>;
            friend class detail::ram_pages;
            friend class detail::ept_root;
            friend class detail::dma_bind;
            friend class detail::mem_coord;
            hvmem(hv &, std::uint64_t mem_cookie, const hvmem_cfg &) noexcept;
            ~hvmem() noexcept;
            [[nodiscard]] status open() noexcept;
            [[nodiscard]] bool closed_for_release() const noexcept;
            void release_closed() noexcept;     // 正常归还，硬件已关闭；可立即回收固定槽。
            void retire(retire_note) noexcept;  // 先安全登记/关准入，再计数，不等待硬件。

            hv &_hv;
            std::uint64_t _mem_cookie{};
            std::uint64_t _next_alloc{1};
            hvmem_cfg _cfg{};
            detail::ram_pages *_ram{};  // 独占拥有；外部仅持 ram_id 值。
            detail::ept_root _ept;
            detail::dma_bind _dma;  // 可为空态，不另设公开 DMA owner。
            hvcpu *_cpus{};         // 使用本 mem 的 CPU；由 hv 持有实际对象。
            hvmem *_next{};         // hv 的拥有链表。
            hvmem_info _info{};
            std::atomic<bool> _entry_closed{true};
            bool _retired{};
            retire_note _retire_note{};
    };

    class hvcpu final {
        public:
            hvcpu(const hvcpu &) = delete;
            hvcpu &operator=(const hvcpu &) = delete;
            hvcpu(hvcpu &&) = delete;
            hvcpu &operator=(hvcpu &&) = delete;

            [[nodiscard]] status query(hvcpu_info &) const noexcept;
            [[nodiscard]] status get_state(guest_level, state_group, x86_state &) noexcept;
            [[nodiscard]] status set_state(guest_level, state_group, const x86_state &) noexcept;
            [[nodiscard]] status translate(guest_level, std::uint64_t linear, mem_access, xlat_result &) noexcept;
            [[nodiscard]] status set_traps(const x86_traps &) noexcept;
            [[nodiscard]] status read_msr(guest_level, std::uint32_t index, std::uint64_t &out) noexcept;
            [[nodiscard]] status write_msr(guest_level, std::uint32_t index, std::uint64_t value) noexcept;
            [[nodiscard]] status get_xsave(guest_level, std::span<std::byte>) noexcept;
            [[nodiscard]] status set_xsave(guest_level, std::span<const std::byte>) noexcept;
            [[nodiscard]] status cpuid(std::uint32_t leaf, std::uint32_t subleaf, x86_cpuid &) noexcept;
            [[nodiscard]] status set_tsc(const tsc_transform &) noexcept;

            [[nodiscard]] status prepare_insn(const insn_plan &, insn_ticket &out) noexcept;
            [[nodiscard]] insn_result retire_insn(const insn_ticket &, const insn_values &) noexcept;
            [[nodiscard]] status complete_insn(const insn_ticket &) noexcept;
            [[nodiscard]] status cancel_insn(const insn_ticket &) noexcept;
            void poison_insn(const insn_ticket &) noexcept;

            [[nodiscard]] status run(const run_req &, timeout, run_result &) noexcept;
            [[nodiscard]] status join(timeout, run_result &) noexcept;
            [[nodiscard]] status kick() noexcept;
            [[nodiscard]] status quiesce(timeout) noexcept;
            [[nodiscard]] status resume() noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;

            /* 创建：paused，绑定 mem 与固定 pcpu；普通 VM 看不到 VMCS/EPTP/VMXON。
             * 状态：无在途请求时访问；set_state 先校验整组，硬件发布失败锁存状态。
             *       get_state 只写请求组；segments 含表寄存器，control 含 EFER/PAT。
             *       L2 视图需有效 Nested context；MSR/XSAVE 仅操作 Guest 状态。
             * translate：返回外层 GPA、Guest 异常或待反射 Nested exit。nested_exit
             *            已登记待反射状态，VM 停止模拟且不推进 RIP，不投机翻译后续页。
             *            V1 要求相关 CPU 全部静止且排除写分页来源的 DMA，直到消费完成。
             *            标量写先翻译全部片段；REP 按元素推进；不支持通用锁定 RMW。
             * run：ok 返回完整报告，报告自身可含进入失败；pending 后只能 join，
             *      不能重新提交。请求先复制到 _run，AP 不保存调用方栈地址。
             * join：只收取当前 sequence 的缓存报告，不再执行；重复 join 返回相同报告。
             *       新 run 接受后才推进 sequence，且要求上一报告已经收取。
             * 事件：machine_input 由 Nested 路由，at_l1/at_l2 定向同步事件。
             *       in_delivery 的完整事件由 HV 保留；拒绝新 _has_event，无新事件的 run
             *       可继续旧交付，沿用原 cookie/提交序列。未知证据禁止重试。
             *       accepted 是已消费证据，不表示处理函数结束；VM 用收据结算预约。
             * kick：只是请求；quiesce 先关闸，ok 才证明本 CPU 停止且 Host 可安全收尾。
             * resume：只开闸，核对 CPU/mem/nested 健康和收据状态，不执行 Guest。
             * try_close：续接关闭，未收取末次报告时返回 pending，先 join 再继续。
             *            ok 不自行 delete this；仅 hv 在 owner 交回后销毁 record。
             * retired：无 VM 调用方时，reap 可仅为清理归档报告，不能再提交软件事件。
             *          不完整或 host-unsafe 证据始终隔离，不能假定释放条件已经成立。
             *
             * 模拟指令提交（V1 仅已有验证路径支持的 quiet 标量指令）：
             * - VM 先验证 opcode/权限/宽度、完成必要翻译；Guest/Nested fault 不进入事务。
             * - prepare 核验内部当前已收取的真实 exit、cpu cookie/sequence/level/RIP 与
             *   state revision；捕获 quiet debug/event 证据、next RIP 和固定 GPR mask。
             * - 普通 set_state/MSR/XSAVE/Nested 变化使旧 exit 失去退休资格；prepare 后
             *   冻结整颗 CPU，禁止 run/resume 和会改变证据的状态/翻译/时钟操作。
             *   CPU 静止与 Guest/Nested 分页源保护区间须持续到设备访问完成。
             * - retire 先把值复制到 _insn 并转 committing，再写必要 GPR/RSP、
             *   RF、STI/MOV-SS blocking、RIP，以及所需 Nested 后续状态；保持 NMI blocking。
             *   每个硬件回调后核验 guard；部分写失败保留阶段、poison、禁止再进入。
             * - 同一 ticket 只尝试一次；重复/过期/错CPU/错层级均拒绝，不重写硬件，
             *   不返回可被误当成新成功的缓存 committed。VM 不重复 publish。
             *   一个真实退出也只准完成一次：不能在 complete 后用同一sequence申请新nonce
             *   再退休。仅无任何效果的成功cancel允许重新prepare；状态修改仍使旧exit失效。
             *   complete/cancel/poison也校验完整身份；迟到旧poison不能污染新sequence的slot。
             * - 每个设备/硬件adapter设置设备guard._failed时须立即联动poison_insn；
             *   HV在每个硬件步骤后检查自身slot._poisoned，不借用可销毁的VM guard指针。
             * - committed 后门禁仍被事务占用；设备状态发布及必要后续动作成功，才可
             *   complete。complete 只解除事务占用，不 resume，也不撤销并发 quiesce。
             * - cancel 只允许 prepared 且未写架构状态；调用方还须证明无外部副作用。
             *   外部 RAM/磁盘/I/O 已写或不确定时必须 poison，不能以丢副本冒充回滚。
             * - AP 结果不确定保留 slot/所有依赖并隔离；本地 Host 不安全不能返回此 API。
             * - 未完成的设备事务由 VM 收束；owner 退役时关闭事务，不能静默提交设备事件。
             */

        private:
            friend class hv;
            friend class hvmem;
            friend class owner<hvcpu>;
            friend class detail::pcpu;
            friend class detail::nested;
            friend class detail::mem_coord;
            hvcpu(hv &, hvmem &, detail::pcpu &, const hvcpu_cfg &) noexcept;
            ~hvcpu() noexcept;
            [[nodiscard]] status open() noexcept;
            [[nodiscard]] bool closed_for_release() const noexcept;
            void release_closed() noexcept;
            void retire(retire_note) noexcept;

            hv &_hv;
            hvmem *_mem{};          // 活跃使用引用；try_close 成功后解除。
            detail::pcpu *_pcpu{};  // 固定 owner 引用；执行期间由 pcpu 协议排他。
            hvcpu_cfg _cfg{};
            // 独占：VMCS01、原 lvn_context、FX/MSR/Host 恢复和 entry 证据。
            // lvn_context 继续是冻结布局的 C/POD + 汇编 ABI，不继承、不加虚函数。
            detail::cpu_arch_data *_arch{};
            detail::nested _nested;
            detail::run_slot _run{};  // 持久请求/报告，不随 run 超时退出而销毁。
            detail::insn_slot _insn{};
            std::uint64_t _cpu_cookie{}, _state_gen{}, _next_insn_nonce{1};
            x86_event _pending_event{};  // 跨 run 的原始事件，不能只留 cookie/receipt。
            event_receipt _event_receipt{};
            hvcpu *_next{};      // hv 的拥有链表。
            hvcpu *_mem_next{};  // mem 的使用者链表。
            std::atomic<bool> _entry_closed{true};
            hvcpu_state _state{hvcpu_state::paused};
            bool _retired{};
            retire_note _retire_note{};
            // _entry_closed 只是门禁信号；检查与提交必须由后端原子化/加锁串行化。
    };

    // --------------------------- VM：逻辑机器 -------------------------------

    struct vclock_cfg {
            std::uint64_t _guest_tsc_hz{};  // 0 = start 时选择源频率并保存为机器频率。
            bool _stop_while_paused{true};
    };

    class vclock final {
        public:
            explicit vclock(const vclock_cfg &) noexcept;
            vclock(const vclock &) = delete;
            vclock &operator=(const vclock &) = delete;
            vclock(vclock &&) = delete;
            vclock &operator=(vclock &&) = delete;

            [[nodiscard]] status start(const clock_sample &) noexcept;
            [[nodiscard]] status pause(const clock_sample &) noexcept;
            [[nodiscard]] status resume(const clock_sample &) noexcept;
            [[nodiscard]] status now(const clock_sample &, std::uint64_t &guest_ns) const noexcept;
            [[nodiscard]] status transform_for(const clock_sample &, tsc_transform &) const noexcept;

        private:
            vclock_cfg _cfg{};
            std::uint64_t _ref_origin_ns{}, _guest_origin_ns{}, _pause_ref_ns{};
            std::uint64_t _paused_ns{}, _src_epoch{};
            bool _started{}, _paused{};
            // 不拥有物理参考页，不读 MSR，不写 VMCS；共享同一机器时间策略。
    };

    enum class region_kind : std::uint8_t { ram, rom, mmio };

    struct region_info {
            gpa _start{};
            std::uint64_t _bytes{};
            region_kind _kind{};
            mem_access _perms{};
    };

    class vmem final {
        public:
            vmem(const vmem &) = delete;
            vmem &operator=(const vmem &) = delete;
            vmem(vmem &&) = delete;
            vmem &operator=(vmem &&) = delete;

            [[nodiscard]] status add_ram(gpa, std::uint64_t bytes, mem_access) noexcept;
            [[nodiscard]] status add_rom(gpa, std::span<const std::byte> image) noexcept;
            [[nodiscard]] status add_mmio(gpa, std::uint64_t bytes) noexcept;
            [[nodiscard]] status map_io(gpa, io_res &, std::uint64_t offset, std::uint64_t bytes, mem_access) noexcept;
            [[nodiscard]] status describe(gpa, region_info &) const noexcept;
            [[nodiscard]] copy_result read(gpa, std::span<std::byte>) noexcept;
            [[nodiscard]] copy_result write(gpa, std::span<const std::byte>) noexcept;

        private:
            friend class vmm;
            friend class vm;
            friend class vcpu;
            vmem(vm &, owner<hvmem> &&) noexcept;
            ~vmem() noexcept;
            // Hardware memory is created by VMM and transferred at construction.
            [[nodiscard]] status open() noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;
            vm &_vm;
            owner<hvmem> _mem;
            // 拥有布局记录；每条仅存 ram_id，不拥有第二份 RAM，不存 HPA/EPTP。
            detail::mem_region *_regions{};
            lifecycle _phase{};
            // 先登记区域构建记录，再分配/发布映射；失败仍持有记录，禁止假装可重试新增。
            // records 保存 ram_id/IO 引用与清理阶段；describe 只返回已完整发布的布局。
            // add_mmio 只登记设备模拟区域并保留 EPT hole；map_io 才映射宿主授权资源。
    };

    enum class vcpu_role : std::uint8_t { bsp, ap };

    struct vcpu_policy {
            std::uint32_t _cpuid_profile{};
            std::uint32_t _compat_profile{};
    };

    struct vcpu_cfg {
            hvcpu_cfg _cpu{};
            vcpu_role _role{};
            vcpu_policy _policy{};
    };

    struct event_resv {
            x86_event _event{};
            std::uint64_t _submitted_seq{};
            std::uint64_t _src_ticket{};
            bool _active{};
            bool _settled{};
    };

    class vcpu final {
        public:
            vcpu(const vcpu &) = delete;
            vcpu &operator=(const vcpu &) = delete;
            vcpu(vcpu &&) = delete;
            vcpu &operator=(vcpu &&) = delete;

            [[nodiscard]] std::uint32_t id() const noexcept;
            [[nodiscard]] status get_state(guest_level, state_group, x86_state &) noexcept;
            [[nodiscard]] status set_state(guest_level, state_group, const x86_state &) noexcept;
            [[nodiscard]] status raise_irq(std::uint8_t vector) noexcept;
            [[nodiscard]] status raise_nmi() noexcept;
            [[nodiscard]] status apply_startup(const x86_state &) noexcept;

        private:
            friend class vmm;
            friend class vm;
            friend class vdevs;
            vcpu(vm &, const vcpu_cfg &, owner<hvcpu> &&) noexcept;
            ~vcpu() noexcept;
            [[nodiscard]] status open() noexcept;  // Uses the already-bound hardware CPU.
            [[nodiscard]] status run_one(std::uint64_t budget_ns, timeout, run_result &) noexcept;
            [[nodiscard]] status join(timeout, run_result &) noexcept;
            [[nodiscard]] status settle_event(const run_result &) noexcept;
            [[nodiscard]] status handle_cpu_exit(const vm_exit &) noexcept;
            [[nodiscard]] status quiesce(timeout) noexcept;
            [[nodiscard]] status resume() noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;

            vm &_vm;
            vcpu_cfg _cfg{};
            owner<hvcpu> _cpu;
            detail::lapic_data *_lapic{};  // 拥有逻辑 LAPIC；真实 VMCS/APIC 投影在 HV。
            event_resv _event{};           // 软件预约；凭 host-safe 收据才结算。
            std::uint64_t _settled_seq{};
            vcpu *_next{};  // vm 的拥有链表，已登记后才 open。
            bool _runnable{}, _wait_sipi{};
            // 不再保存另一份权威 GPR/CR 镜像，不拥有 VMCS 或 nested_l1_context。
    };

    /* 一台机器的具体设备组合：先组合原有设备状态，随后按真实设备逐个迁移。
     * 不建立 device_base 抽象树；Linux/Windows/OVMF 差异使用 profile/启动函数。
     */
    class vdevs final {
        public:
            vdevs(const vdevs &) = delete;
            vdevs &operator=(const vdevs &) = delete;
            vdevs(vdevs &&) = delete;
            vdevs &operator=(vdevs &&) = delete;

        private:
            friend class vm;
            explicit vdevs(vm &) noexcept;
            ~vdevs() noexcept;
            [[nodiscard]] status open(std::uint32_t machine_profile) noexcept;
            [[nodiscard]] status begin_txn(vcpu &, const run_result &, detail::dev_txn *&out) noexcept;
            [[nodiscard]] status handle_io(vcpu &, const vm_exit &, detail::dev_txn &) noexcept;
            [[nodiscard]] status handle_mem(vcpu &, const vm_exit &, detail::dev_txn &) noexcept;
            [[nodiscard]] status stage_io(vcpu &, const vm_exit &, detail::dev_txn &) noexcept;
            [[nodiscard]] status stage_mem(vcpu &, const vm_exit &, detail::dev_txn &) noexcept;
            void publish(detail::dev_txn &) noexcept;
            [[nodiscard]] status finish_effects(detail::dev_txn &) noexcept;
            void poison(vcpu &, detail::dev_txn &) noexcept;
            [[nodiscard]] status poll(const clock_sample &) noexcept;
            [[nodiscard]] status quiesce(timeout) noexcept;
            [[nodiscard]] status resume() noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;
            vm &_vm;
            // 拥有 PIC/IOAPIC/HPET/RTC/UART/virtio-blk、块任务与物理设备借用。
            // quiesce 需排空异步 RAM 访问并取得设备 DMA 停止凭据。
            detail::dev_data *_data{};
            // 事务 slot/staged副本来自本对象的固定存储；busy/failed/阶段不随副本一起复制。
            // handle_* 驱动：decode/准入/翻译 -> hvcpu.prepare_insn -> stage/外部效果
            // -> hvcpu.retire_insn -> 无失败的本地 publish -> finish_effects
            // -> hvcpu.complete_insn。完成前保持设备互斥与CPU事务占用。
            // publish 必须同时满足 _code==ok 且 _progress==committed，不能只看其中一个字段。
            // RAM/磁盘/IRQ/used.idx 等一旦已写或不确定，dev_effects 必须标记并保留。
            // 调用可能产生外部效果的callback前先标uncertain，不能等其返回才标记。
            // begin绑定原始报告的sequence/level/CPU；不得用“当前sequence”为旧exit背书。
            // 任一后续失败 poison CPU+设备，禁止重播；不把 transport 副本称为完整回滚。
            // 已有异步块工作跨事务寿命，继续由 dev_data 持有 RAM/queue/backing引用；
            // 指令 complete 或 scope退出不能释放任务，reset/close先drain它们。
    };

    struct vm_cfg {
            hvmem_cfg _mem{};
            vclock_cfg _clock{};
            std::uint32_t _machine_profile{};
            std::span<const vcpu_cfg> _cpus{};  // 创建期间复制，不保留 span。
    };

    enum class vm_state : std::uint8_t { opening, paused, running, stopping, closing, closed, failed, quarantined };
    enum class close_step : std::uint8_t {
        none,
        close_entry,
        collect_runs,
        stop_devs,
        detach_dma,
        close_cpus,
        close_devs,
        close_mem,
        done
    };

    struct vm_info {
            vm_id _id{};
            vm_state _state{};
            std::uint32_t _cpu_count{};
            close_step _cleanup{};
    };

    struct step_result {
            std::uint32_t _vcpu_id{};
            run_result _run{};
            bool _idle{};
    };

    class vm final {
        public:
            vm(const vm &) = delete;
            vm &operator=(const vm &) = delete;
            vm(vm &&) = delete;
            vm &operator=(vm &&) = delete;

            [[nodiscard]] vm_info query() const noexcept;
            [[nodiscard]] vmem &mem() noexcept;
            [[nodiscard]] vcpu *find_cpu(std::uint32_t vcpu_id) noexcept;
            [[nodiscard]] status start() noexcept;
            [[nodiscard]] status step(std::uint64_t budget_ns, timeout, step_result &) noexcept;
            [[nodiscard]] status pause(timeout) noexcept;
            [[nodiscard]] status resume() noexcept;

            // pause 保存机器：关闭全部 entry -> 收取报告 -> 排空设备访问 -> 应用时钟策略。
            // 只有 _stop_while_paused 才冻结虚拟时间，否则暂停期间仍按参考时钟前进。
            // pending 仍是 stopping，不能当作 paused；resume 失败关回已开启的准入。
            // step 负责选可运行 CPU、收报告/结算事件、分派退出，异步运行不重复提交。

        private:
            friend class vmm;
            friend class vcpu;
            friend class vmem;
            friend class vdevs;
            vm(vm_id, const vclock_cfg &, owner<hvmem> &&) noexcept;
            ~vm() noexcept;  // vmm 只在 close 全部完成后调用，保持所有回调地址稳定。
            [[nodiscard]] status open(const vm_cfg &) noexcept;
            [[nodiscard]] status try_close(timeout) noexcept;
            [[nodiscard]] status handle_exit(vcpu &, const run_result &) noexcept;

            // VMM allocates/assembles components; VM has no manager/HV back reference.
            vm_id _id{};
            vmem _mem;  // 拥有；设备和 CPU 关闭后才可销毁。
            vclock _clock;
            vdevs _devs;
            vcpu *_cpus{};  // 拥有稳定 CPU 列表，包含部分 open 失败项。
            vm *_next{};    // vmm 的拥有链表，不是外部共享所有权。
            std::uint32_t _cpu_count{}, _next_cpu{};
            vm_state _state{vm_state::opening};
            close_step _cleanup{close_step::none};
            // 先关 CPU -> 排空设备/DMA -> 关 hvcpu -> 关设备 -> 关 hvmem。
            // 任一步 pending/失败保持整个 vm 与 _cleanup，不得销毁剩余成员。
            // close_cpus 只关 hvcpu；逻辑 vcpu/LAPIC 保留到 close_devs 解除路由、
            // 回调和借用后才允许析构。不能在 close_cpus 阶段删除 _cpus 链表。
    };

    class vmm final {
        public:
            vmm(host_ops &, const hv_ops &, obj_pools &, std::uint64_t vmm_cookie) noexcept;
            ~vmm() noexcept;  // 要求 shutdown 成功；root 不能把自己退役给自己。
            vmm(const vmm &) = delete;
            vmm &operator=(const vmm &) = delete;
            vmm(vmm &&) = delete;
            vmm &operator=(vmm &&) = delete;

            [[nodiscard]] status open(const hv_cfg &) noexcept;
            [[nodiscard]] status caps(hv_caps &) const noexcept;
            [[nodiscard]] cleanup_info cleanup_stats() const noexcept;
            [[nodiscard]] status create_vm(const vm_cfg &, vm_id &out) noexcept;
            [[nodiscard]] vm *find_vm(vm_id) noexcept;
            [[nodiscard]] status destroy_vm(vm_id, timeout) noexcept;
            [[nodiscard]] status reap(timeout) noexcept;
            [[nodiscard]] status shutdown(timeout) noexcept;

            /* create_vm：out 先清零，稳定 vm 先登记进 _vms 再 open。
             * 部分失败仍返回非零清理句柄；后续 destroy_vm / shutdown 继续原进度。
             * find_vm 返回短期借用，由管理协调者使用；不跨成功 destroy_vm 保留。
             * destroy_vm 成功才使 ID 失效并销毁 vm；generation 不复用、不回绕。
             * reap 只推进已经 closing/failed 的 VM 和 HV retired 资源，不清理活动 VM。
             * shutdown 先拒绝新请求，关闭全部 VM，再 drain hv，最后停物理 VMX 会话。
             * root 初始化失败也需要 shutdown；所有宿主服务仍须存活。
             */

        private:
            friend class vm;
            friend class vcpu;
            friend class vmem;
            friend class vdevs;
            [[nodiscard]] status assemble_vm(vm &, const vm_cfg &) noexcept;
            // Allocates/registers stable logical components and binds HV-created resources.
            [[nodiscard]] status reserve_slot(pool_kind, std::size_t bytes, std::size_t alignment, void *&out) noexcept;
            void release_slot(pool_kind, void *) noexcept;
            host_ops &_host;
            obj_pools &_pools;  // boot 提供的稳定固定池，比 vmm 及其 hv 长寿。
            hv _hv;             // 先构造、后销毁，寿命覆盖全部 vm/retired 记录。
            vm *_vms{};         // 唯一拥有；每个节点稳定分配且显式销毁。
            std::uint64_t _vmm_cookie{};
            std::uint64_t _next_gen{1};
            lifecycle _phase{};
    };

    /*
     * 源码迁移归属（渐进替换，不需要一次把全仓库编译成 C++）：
     *
     * vmm              hv/core/instance.*, guest_control.* 的管理/代次/生命周期
     * vm               hv/core/firmware_vm.h, firmware_managed.inc 的机器组合
     * vcpu             firmware_vcpu.h 的 LAPIC/软件事件/逻辑启动与运行策略
     * hvcpu            同文件 native/state/mode/event_commit，linux_vcpu_*，VMCS01
     * pcpu             firmware_cpu.h, firmware_host_pool.h, AP mailbox/VMXON
     * vmem             firmware_layout.*, boot/ROM 装载、Guest RAM 区域用途
     * hvmem/ram_pages   firmware_memory.* 的 backing、所有权与部分失败清理
     * ept_root         firmware_memory.* 的 EPT/control page/失效与引用提交
     * nested           firmware_nested.h, nested_vmx.*, nested_ept_sparse.*
     * dma_bind         pci_passthrough.c 的 assignment；底层仍通过 host_dma
     * vdevs            firmware_vm_devices、devices 目录的具体设备与任务
     * vclock           firmware_tsc_* 中 Guest 时间策略
     * refclock         hv/host/reference_clock.* 的宿主参考页与采样状态
     * mem_coord        typed_root_atomic/maintenance、typed_root_registry、cache_mp_*
     * insn_slot        arch/x86/vmx/retire.h 与设备侧 stage/commit/poison 契约
     *
     * 继续保留为 struct/自由函数：请求/报告/寄存器帧、布局计划、VMX capability
     * 解码、EPT12 walker、指令解码、纯验证算法。现有汇编入口继续 C ABI。
     * cache_page/cache_mp_transition/domain_typed_lease 的已验证状态机由 hv 的
     * mem_coord 私有实现统一承接；普通 mem 不暴露 UC/WT 任意切换。
     *
     * 实现关口：
     * 1. 先实现 stable record 登记/retire/reap 和 root shutdown，才启用 owner 析构。
     *    若暂时没有该设施，析构必须要求已关闭并 fail-stop，不能临时用 delete。
     * 2. CMake 开启 CXX，并把所有 C 专用 ABI/宏/机器选项等价覆盖到 CXX。
     * 3. 使用 -std=c++20 -ffreestanding -fno-exceptions -fno-rtti；保留 no-red-zone、
     *    general-regs-only 等现有约束。std::span/std::atomic 可用性需按目标工具链核验。
     * 4. 最终链接要审查编译器运行时符号和启动初始化；本文件语法检查不证明这一点。
     * 5. C++20 不提供 std::expected/std::scope_exit；本草案不依赖它们。
     * 6. 固定池先 reserve -> placement构造 -> 登记 -> 申请硬件；失败前已登记的槽
     *    不能提前复用。页资源使用现有PMM且保留free失败进度，不引入隐式heap。
     * 7. 大池用 constinit 全零 raw_pool。核验 readelf/size/link map 的
     *    BSS/NOBITS、data、kernel span和未定义符号；constinit不保证BSS或无析构注册。
     *    .bss仍占运行内存与内核地址范围；按实际profile预算池容量，不预留所有最大值。
     * 8. 正常测试要求 _abandoned_owners=0 且异常退役增量=0；故障注入测试对
     *    construction_rollback/close_incomplete/explicit_defer逐项匹配预期，drain后
     *    _retired_live=0（不可恢复隔离另列预期）。不依靠“reap最终清空”掩盖漏关。
     *    多步构建中成功子对象的回滚必须显式 defer_cleanup(construction_rollback)。
     */

}  // namespace syle

#endif  // syle_cpp20_classes_hpp
