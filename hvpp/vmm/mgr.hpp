#ifndef SYLE_VMM_MGR_HPP
#define SYLE_VMM_MGR_HPP

#include <limits.h>
#include <stdint.h>

#include <hv/hv.hpp>
#include "../vm/guest_control.h"
#include "../vm/vm.hpp"
#include "admit.hpp"
#include "quota.hpp"
#include "sched.hpp"

namespace vmm {

    // 对已注册后端上下文执行的纯宽度准入查询；requested == 0 表示使用默认宽度。
    using width_admission = bool (*)(const void *, unsigned requested) noexcept;

    // 显式槽位策略配置，彻底消除隐式全局单例指针推断。
    struct slot_policy {
        uint64_t generation_base{0};
        uint64_t generation_limit{static_cast<uint64_t>(INT64_MAX)};
        bool boot_profile_only{false};
    };

    // 非重入同步内存解绑/销毁钩子，仅在 vmm::mgr::shutdown() 转换守卫下且发布 EMPTY 前调用。
    struct memory_binding_hooks {
        const void *tag{};
        void *context{};
        void (*on_unbind)(void *) noexcept {};
        void (*on_destroy)(void *) noexcept {};
        syle::domain *domain{};
    };

    // VMM 唯一对外门面与公开 VM 生命周期状态机独占所有者：
    // EMPTY -> READY -> RUNNING -> STOPPED -> QUARANTINED -> POWERED_OFF。
    // 内部组合三大私有策略引擎（sched / quota / admit），统一驱动 vm 执行机制。
    class mgr final {
        public:
            explicit mgr(uint64_t bootstrap_manager = 1, slot_policy policy = {}) noexcept;
            ~mgr() noexcept;
            mgr(const mgr &) = delete;
            mgr &operator=(const mgr &) = delete;
            mgr(mgr &&) = delete;
            mgr &operator=(mgr &&) = delete;

            void configure_slot(slot_policy policy) noexcept {
                if (_phase == HV_INSTANCE_EMPTY && !_transitioning && !_op_busy)
                    _slot_policy = policy;
            }
            [[nodiscard]] const slot_policy &policy_config() const noexcept { return _slot_policy; }

            [[nodiscard]] bool initialize(uint64_t owner, const guest_backend *, void *,
                                          const hv_instance_resources *, void *resource_context,
                                          width_admission admit = nullptr) noexcept;
            [[nodiscard]] int64_t enable() noexcept;
            [[nodiscard]] int64_t disable() noexcept;
            [[nodiscard]] int64_t shutdown() noexcept;
            [[nodiscard]] int64_t call(uint64_t owner, uint64_t operation, uint64_t handle,
                                       uint64_t argument) noexcept;
            [[nodiscard]] int64_t exit_manager() noexcept;
            [[nodiscard]] bool powered_off() const noexcept;

            // 公开生命周期状态机只读查询。
            [[nodiscard]] syle_guest_state state() const noexcept { return _guest_state; }
            [[nodiscard]] uint64_t handle() const noexcept { return _handle; }
            [[nodiscard]] uint64_t generation() const noexcept { return _generation; }
            [[nodiscard]] hv_instance_phase phase() const noexcept { return _phase; }

            // 仅在管理守卫下且工作核回收完成后采集快照。
            [[nodiscard]] uint64_t running_handle() const noexcept {
                return vm_operational() && _guest_state == SYLE_GUEST_RUNNING ? _handle : 0;
            }
            [[nodiscard]] bool register_service(const hv_instance_service *, void *,
                                                const void **hv_identity) noexcept;

            [[nodiscard]] bool can_bind_memory(bool fresh) const noexcept;
            [[nodiscard]] void *memory_owner(const void *expected_tag) const noexcept {
                return expected_tag && _memory_hooks.tag == expected_tag ? _memory_hooks.context : nullptr;
            }
            [[nodiscard]] syle::vmem *attach_memory(syle::domain::slat_view, const void *machine,
                                                    const hv_instance_service *, memory_binding_hooks,
                                                    const void **provider) noexcept;
            [[nodiscard]] bool rebind_memory_service(const hv_instance_service *, const void *tag, void *context,
                                                     const void **provider) noexcept;
            [[nodiscard]] bool detach_memory(const void *tag) noexcept;

            // 受控组件访问与生命周期委托（全部经由 vm 公共接口）。
            [[nodiscard]] syle::vcpu *cpu(unsigned id) noexcept {
                return _vm.cpu(id);
            }

            [[nodiscard]] syle::vcpu *create_cpu(unsigned id, syle::vp &hw) noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return nullptr;
                return _vm.create_cpu(id, hw);
            }

            [[nodiscard]] bool destroy_cpu(unsigned id) noexcept {
                if (_manager_closed)
                    return false;
                const bool allowed_phase =
                    (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED ||
                     _phase == HV_INSTANCE_DRAINING);
                if (!allowed_phase || (_transitioning && _phase != HV_INSTANCE_DRAINING))
                    return false;
                return _vm.destroy_cpu(id);
            }

            void tick_timers(uint64_t now_ns) noexcept {
                if (vm_operational())
                    _vm.tick_timers(now_ns);
            }

            [[nodiscard]] bool tick_timers() noexcept {
                uint64_t now = 0;
                if (!clock_now_ns(now))
                    return false;
                _vm.tick_timers(now);
                return true;
            }

            [[nodiscard]] syle::vm::run_choice next_run_cpu() noexcept {
                return vm_operational() ? _vm.next_run_cpu() : syle::vm::run_choice{};
            }

            void request_cpu_stop() noexcept { _vm.request_cpu_stop(); }
            [[nodiscard]] bool cpu_stop_acknowledged() const noexcept { return _vm.cpu_stop_acknowledged(); }

            [[nodiscard]] syle::vm::run_result run_cpu(unsigned id, uint32_t pcpu_id,
                                                       syle::hv_exit &legacy_exit) noexcept {
                if (!vm_operational())
                    return {};
                return _vm.run(id, pcpu_id, legacy_exit);
            }

            [[nodiscard]] syle::vm &guest_vm() noexcept { return _vm; }
            [[nodiscard]] bool operational() const noexcept { return vm_operational(); }

            [[nodiscard]] syle::exit_act step_cpu(unsigned id, uint32_t pcpu_id,
                                                  syle::hv_exit &out_exit) noexcept {
                return run_cpu(id, pcpu_id, out_exit).action;
            }

            [[nodiscard]] syle::vmem *memory() noexcept {
                return _vm.memory();
            }

            [[nodiscard]] const syle::domain *owner_domain() const noexcept {
                return _memory_hooks.domain;
            }

            [[nodiscard]] const syle::virq &irq() const noexcept {
                return _vm.irq();
            }

            [[nodiscard]] bool inject_msi(uint32_t dst_vcpu, uint8_t vec) noexcept {
                if (!vm_operational())
                    return false;
                auto *apic = _vm.irq().lapic(dst_vcpu);
                return apic && apic->inject(vec, syle::vlapic::mode_fixed_edge);
            }

            [[nodiscard]] const syle::vclock &clock() const noexcept {
                return _vm.clock();
            }

            // 内部策略引擎访问器（供第 1 阶段过渡期的 hvpp/mach 桥接层与单元测试使用）。
            [[nodiscard]] quota &mem() noexcept {
                return _quota;
            }
            [[nodiscard]] const quota &mem() const noexcept {
                return _quota;
            }

            [[nodiscard]] admit &dev() noexcept {
                return _admit;
            }
            [[nodiscard]] const admit &dev() const noexcept {
                return _admit;
            }

            [[nodiscard]] static constexpr sched::plan plan_waves(unsigned hosts,
                                                                  const unsigned (&width)[sched::slots],
                                                                  unsigned runnable, unsigned fixed, unsigned turn,
                                                                  const unsigned *pinned_base = nullptr) noexcept {
                return sched::schedule_runtime(hosts, width, runnable, fixed, turn, pinned_base);
            }

            [[nodiscard]] syle::pt_bar_routes &guest_bar_routes() noexcept { return _vm.guest_bar_routes(); }

            [[nodiscard]] syle::bus &bus_devs() noexcept {
                return _vm.devs();
            }

            [[nodiscard]] syle::hv &arch() noexcept {
                return _hv;
            }

            // 受控 HV 后端初始化与关闭（强制检查 VMM 阶段与非转换态）。
            template <class Backend>
            [[nodiscard]] syle::hv_status init_hv_backend(const syle::host_ops &ops) noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return syle::hv_status::invalid_state;
                return _hv.init_backend<Backend>(ops);
            }

            [[nodiscard]] syle::hv_status shutdown_hv_backend() noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return syle::hv_status::invalid_state;
                return _hv.shutdown_backend();
            }

            // 受控 VM 宿主机操作、时钟与设备解绑。
            [[nodiscard]] bool bind_vm_host_ops(const syle::vm_host_ops &ops) noexcept {
                return vm_operational() && _vm.bind_host_ops(ops);
            }

            [[nodiscard]] bool bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
                return vm_operational() && _vm.bind_c_clock(ctx, sample_ns);
            }

            [[nodiscard]] bool bind_clock_sampler(syle::vclock::sample_fn sampler, void *ctx,
                                                  bool freeze_on_pause = true) noexcept {
                return vm_operational() && _vm.bind_clock_sampler(sampler, ctx, freeze_on_pause);
            }

            [[nodiscard]] bool clock_now_ns(uint64_t &out) const noexcept {
                return !_manager_closed && _phase == HV_INSTANCE_ENABLED &&
                       _guest_state != SYLE_GUEST_EMPTY && _vm.clock().now_ns(out);
            }

            [[nodiscard]] bool unbind_devices() noexcept {
                return !_manager_closed && !_draining_devices && _vm.unbind_devices();
            }

        private:
            enum class quarantine_stage : uint8_t {
                none = 0,
                stop_retry,
                drain_retry,
                release_retry,
                teardown_retry,
                terminal,
            };

            [[nodiscard]] bool vm_operational() const noexcept {
                return _phase == HV_INSTANCE_ENABLED && !_manager_closed && !_transitioning &&
                       _guest_state != SYLE_GUEST_EMPTY && _guest_state != SYLE_GUEST_QUARANTINED;
            }

            [[nodiscard]] int64_t stop_locked(bool for_drain = false) noexcept;
            [[nodiscard]] int64_t stop_for_drain_locked() noexcept;
            [[nodiscard]] int64_t quiesce_locked() noexcept;
            [[nodiscard]] int64_t dispose_locked() noexcept;
            [[nodiscard]] int64_t dispatch_call_locked(uint64_t operation, uint64_t handle,
                                                       uint64_t argument) noexcept;
            [[nodiscard]] int64_t disable_locked() noexcept;
            [[nodiscard]] bool drain_devices_clear() noexcept;
            [[nodiscard]] bool drain_memory_clear() noexcept;

            syle::hv _hv{};
            quota _quota{};
            admit _admit{};
            memory_binding_hooks _memory_hooks{};
            syle::vm _vm{};
            width_admission _admit_width{};
            slot_policy _slot_policy{};

            // 公开 VM 生命周期状态机（由 vmm::mgr 独占，已从 vm 彻底剥离）。
            guest_backend _backend{};
            void *_backend_ctx{};
            uint64_t _manager{1};
            uint64_t _generation{};
            uint64_t _handle{};
            syle_guest_state _guest_state{SYLE_GUEST_EMPTY};
            quarantine_stage _quarantine{quarantine_stage::none};
            bool _configured{};
            bool _op_busy{};
            bool _preparing{};
            bool _backend_active{};

            hv_instance_phase _phase{HV_INSTANCE_EMPTY};
            bool _transitioning{};
            bool _draining_devices{};
            bool _manager_closed{};
    };

    // 一次性引导注册到宿主 VMM 控制面；返回非拥有指针，重复注册或已关闭返回 nullptr。
    [[nodiscard]] mgr *register_machine(const guest_backend &backend, void *context,
                                        const hv_instance_resources &resources, void *resource_context,
                                        width_admission admit = nullptr) noexcept;

    [[nodiscard]] mgr *register_secondary(const guest_backend &backend, void *context,
                                          const hv_instance_resources &resources, void *resource_context,
                                          width_admission admit = nullptr) noexcept;

    using management_step = bool (*)(void *) noexcept;
    [[nodiscard]] mgr *register_tertiary(const guest_backend &backend, void *context,
                                         const hv_instance_resources &resources, void *resource_context,
                                         width_admission admit = nullptr) noexcept;

    using pool_executor = bool (*)(void *, unsigned mask, management_step, void **steps) noexcept;
    [[nodiscard]] bool register_pool_executor(pool_executor execute, void *context,
                                              bool (*drain)(void *) noexcept) noexcept;

    using round_executor = bool (*)(void *, bool secondary_first, management_step, void *primary,
                                    void *secondary) noexcept;
    [[nodiscard]] bool register_round_executor(round_executor execute, void *context,
                                               bool (*drain)(void *) noexcept = nullptr) noexcept;

}  // namespace vmm

#endif /* SYLE_VMM_MGR_HPP */
