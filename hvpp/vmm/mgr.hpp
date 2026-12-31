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

enum hv_instance_phase {
    HV_INSTANCE_EMPTY,
    HV_INSTANCE_DISABLED,
    HV_INSTANCE_ENABLED,
    HV_INSTANCE_DRAINING
};

struct hv_instance_resources {
    int (*acquire)(void *context);
    int (*release)(void *context);
};

struct hv_instance_service {
    int (*drain)(void *context);
};

namespace vmm {

    struct assembly_cfg;
    struct assembly_receipt;

    // 对已注册后端上下文执行的纯宽度准入查询；requested == 0 表示使用默认宽度。
    using width_admission = bool (*)(const void *, unsigned requested) noexcept;

    using management_step = bool (*)(void *) noexcept;
    using pool_executor = bool (*)(void *, unsigned mask, management_step, void **steps) noexcept;
    using round_executor = bool (*)(void *, bool secondary_first, management_step, void *primary,
                                    void *secondary) noexcept;

    // 显式槽位策略配置，彻底消除隐式全局单例指针推断。
    struct slot_policy {
        uint64_t generation_base{0};
        uint64_t generation_limit{static_cast<uint64_t>(INT64_MAX)};
        bool boot_profile_only{false};
    };

    // 非重入同步内存解绑/销毁钩子，仅在槽位 shutdown() 转换守卫下且发布 EMPTY 前调用。
    struct memory_binding_hooks {
        const void *tag{};
        void *context{};
        void (*on_unbind)(void *) noexcept {};
        void (*on_destroy)(void *) noexcept {};
        syle::domain *domain{};
    };

    // VMM 全局单一控制面协调器：
    // 唯一持有共享的 vmm::quota 与 vmm::admit 策略引擎，统一管理最多 vmm::sched::slots 个 VM 槽位
    // 状态记录及其公开生命周期状态机（EMPTY -> READY -> RUNNING -> STOPPED -> QUARANTINED -> POWERED_OFF）
    // 与多槽位波次调度编排。
    class mgr final {
        public:
            static constexpr unsigned kMaxSlots = sched::slots;
            static constexpr uint64_t kSecondaryBase = UINT64_C(1) << 62;
            static constexpr uint64_t kTertiaryBase = UINT64_C(3) << 61;

            static constexpr slot_policy kDefaultSlotPolicies[kMaxSlots]{
                {0u, kSecondaryBase - 1u, false},
                {kSecondaryBase, kTertiaryBase - 1u, true},
                {kTertiaryBase, static_cast<uint64_t>(INT64_MAX), false},
            };

            // 单个 VM 槽位状态记录：显式携带 slot_policy 与唯一非零 vm_id，不持有私有 quota/admit。
            class slot final {
                public:
                    explicit slot(mgr *owner = nullptr, uint64_t bootstrap_manager = 1, slot_policy policy = {},
                                  uint64_t vm_id = 1) noexcept;
                    ~slot() noexcept;
                    slot(const slot &) = delete;
                    slot &operator=(const slot &) = delete;
                    slot(slot &&) = delete;
                    slot &operator=(slot &&) = delete;

                    [[nodiscard]] uint64_t vm_id() const noexcept { return _vm_id; }
                    [[nodiscard]] mgr &controller() noexcept { return *_owner; }
                    [[nodiscard]] const mgr &controller() const noexcept { return *_owner; }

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
                    [[nodiscard]] bool rebind_memory_service(const hv_instance_service *, const void *tag,
                                                             void *context, const void **provider) noexcept;
                    [[nodiscard]] bool detach_memory(const void *tag) noexcept;

                    // 受控按槽内存与设备策略委托（自动绑定本槽位非零 vm_id 路由至全局唯一 quota/admit）。
                    [[nodiscard]] bool set_budget(uint64_t limit_bytes) noexcept;
                    [[nodiscard]] bool alloc_mem(uint64_t sz, uint32_t flags, mem_grant &out) noexcept;
                    [[nodiscard]] bool try_free_mem(mem_grant &g) noexcept;
                    [[nodiscard]] bool reap_mem() noexcept;
                    [[nodiscard]] bool has_retained_mem() const noexcept;
                    [[nodiscard]] syle::domain::mapping_policy mem_policy() noexcept;
                    [[nodiscard]] bool authorize_mem(const mem_grant &g, uint64_t gpa, uint8_t permissions,
                                                     uint8_t cache) noexcept;
                    [[nodiscard]] bool share_mem(const mem_grant &g, uint64_t recipient_vm_id, uint64_t gpa,
                                                 uint8_t permissions) noexcept;

                    [[nodiscard]] bool can_assign_dev(uint16_t bdf) const noexcept;
                    [[nodiscard]] bool assign_dev(uint16_t bdf, pt_grant &out) noexcept;
                    [[nodiscard]] bool try_revoke_dev(pt_grant &g) noexcept;
                    [[nodiscard]] bool reap_devs() noexcept;
                    [[nodiscard]] bool has_retained_devs() const noexcept;
                    [[nodiscard]] size_t assigned_dev_count() const noexcept;

                    // 受控按槽 VM 装配与分阶段逆序拆卸委托（经由全局唯一 quota/admit 与本槽位 vm 运作）。
                    [[nodiscard]] bool assemble(const assembly_cfg &cfg, assembly_receipt &receipt) noexcept;
                    [[nodiscard]] bool try_close_vm(assembly_receipt &receipt) noexcept;
                    [[nodiscard]] bool try_release_quota(assembly_receipt &receipt) noexcept;
                    [[nodiscard]] bool try_teardown(assembly_receipt &receipt) noexcept;

                    // 受控组件访问与生命周期委托（全部经由 vm 公共接口）。
                    [[nodiscard]] syle::vcpu *cpu(unsigned id) noexcept { return _vm.cpu(id); }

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

                    [[nodiscard]] syle::vmem *memory() noexcept { return _vm.memory(); }

                    [[nodiscard]] const syle::domain *owner_domain() const noexcept { return _memory_hooks.domain; }

                    [[nodiscard]] const syle::virq &irq() const noexcept { return _vm.irq(); }

                    [[nodiscard]] bool inject_msi(uint32_t dst_vcpu, uint8_t vec) noexcept {
                        if (!vm_operational())
                            return false;
                        auto *apic = _vm.irq().lapic(dst_vcpu);
                        return apic && apic->inject(vec, syle::vlapic::mode_fixed_edge);
                    }

                    [[nodiscard]] const syle::vclock &clock() const noexcept { return _vm.clock(); }

                    [[nodiscard]] syle::pt_bar_routes &guest_bar_routes() noexcept { return _vm.guest_bar_routes(); }

                    [[nodiscard]] syle::bus &bus_devs() noexcept { return _vm.devs(); }

                    [[nodiscard]] syle::hv &arch() noexcept { return _hv; }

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
                        if (!vm_operational())
                            return false;
                        _transitioning = true;
                        const bool ok = _vm.bind_host_ops(ops);
                        _transitioning = false;
                        return ok;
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
                    friend class mgr;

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
                    [[nodiscard]] int64_t acquire_resources() noexcept;
                    [[nodiscard]] int64_t release_resources() noexcept;
                    [[nodiscard]] bool accepts_service(const hv_instance_service *, void *) const noexcept;
                    [[nodiscard]] bool register_service_locked(const hv_instance_service *, void *) noexcept;
                    void reset_resources() noexcept;

                    mgr *_owner{};
                    uint64_t _vm_id{1};
                    slot_policy _slot_policy{};

                    syle::hv _hv{};
                    hv_instance_resources _resources{};
                    void *_resource_context{};
                    bool _resources_owned{};
                    hv_instance_service _service{};
                    void *_service_context{};
                    bool _service_registered{};
                    memory_binding_hooks _memory_hooks{};
                    syle::vm _vm{};
                    width_admission _admit_width{};

                    // 公开 VM 生命周期状态机（由 vmm::mgr::slot 独占，已从 vm 彻底剥离）。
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

            explicit mgr(uint64_t bootstrap_manager = 1,
                         slot_policy primary_policy = kDefaultSlotPolicies[0]) noexcept;
            ~mgr() noexcept;
            mgr(const mgr &) = delete;
            mgr &operator=(const mgr &) = delete;
            mgr(mgr &&) = delete;
            mgr &operator=(mgr &&) = delete;

            // ---------------- 多槽位查询与全局调度编排 ----------------
            [[nodiscard]] slot *slot_at(unsigned index) noexcept {
                return index < kMaxSlots ? &_slots[index] : nullptr;
            }
            [[nodiscard]] const slot *slot_at(unsigned index) const noexcept {
                return index < kMaxSlots ? &_slots[index] : nullptr;
            }
            [[nodiscard]] slot *slot_by_vm_id(uint64_t vm_id) noexcept {
                if (!vm_id || vm_id > kMaxSlots)
                    return nullptr;
                return &_slots[vm_id - 1u];
            }
            [[nodiscard]] slot &primary_slot() noexcept { return _slots[0]; }
            [[nodiscard]] const slot &primary_slot() const noexcept { return _slots[0]; }
            [[nodiscard]] unsigned registered_slots() const noexcept { return _registered; }

            [[nodiscard]] slot *register_slot(unsigned index, const guest_backend *backend, void *context,
                                              const hv_instance_resources *resources, void *resource_context,
                                              width_admission admit = nullptr) noexcept;
            [[nodiscard]] bool install_pool_executor(pool_executor execute, void *context,
                                                     bool (*drain)(void *) noexcept) noexcept;
            [[nodiscard]] bool install_round_executor(round_executor execute, void *context,
                                                      bool (*drain)(void *) noexcept = nullptr) noexcept;
            [[nodiscard]] int64_t group_enable() noexcept;
            [[nodiscard]] int64_t group_disable() noexcept;
            [[nodiscard]] int64_t group_call(uint64_t op, uint64_t handle, uint64_t argument) noexcept;
            [[nodiscard]] int64_t group_exit() noexcept;
            [[nodiscard]] bool group_powered_off() noexcept;
            [[nodiscard]] bool group_register_service(const hv_instance_service *service, void *context,
                                                      const void **hv_identity) noexcept;

            // ---------------- 受控全局内存配额与跨 VM 共享门面 ----------------
            [[nodiscard]] bool bind_mem_backend(const mem_backend_ops &ops, void *ctx) noexcept {
                return _quota.bind_backend(ops, ctx);
            }
            [[nodiscard]] bool set_global_budget(uint64_t limit_bytes) noexcept {
                return _quota.set_global_budget(limit_bytes);
            }
            [[nodiscard]] bool set_vm_budget(uint64_t vm_id, uint64_t limit_bytes) noexcept {
                return _quota.set_vm_budget(vm_id, limit_bytes);
            }
            [[nodiscard]] uint64_t global_budget() const noexcept { return _quota.global_budget(); }
            [[nodiscard]] uint64_t vm_budget_limit(uint64_t vm_id) const noexcept {
                return _quota.vm_budget_limit(vm_id);
            }
            [[nodiscard]] uint64_t mem_active_bytes(uint64_t vm_id = 0) const noexcept {
                return _quota.active_bytes(vm_id);
            }
            [[nodiscard]] uint64_t mem_retained_bytes(uint64_t vm_id = 0) const noexcept {
                return _quota.retained_bytes(vm_id);
            }
            [[nodiscard]] uint64_t mem_used_bytes(uint64_t vm_id = 0) const noexcept {
                return _quota.used_bytes(vm_id);
            }
            [[nodiscard]] bool can_alloc_mem(uint64_t vm_id, uint64_t sz) const noexcept {
                return _quota.can_allocate(vm_id, sz);
            }
            [[nodiscard]] bool alloc_mem(uint64_t vm_id, uint64_t sz, uint32_t flags, mem_grant &out) noexcept {
                return _quota.alloc(vm_id, sz, flags, out);
            }
            [[nodiscard]] bool try_free_mem(uint64_t vm_id, mem_grant &g) noexcept {
                return _quota.try_free(vm_id, g);
            }
            [[nodiscard]] bool reap_mem(uint64_t vm_id) noexcept { return _quota.reap(vm_id); }
            [[nodiscard]] bool has_retained_mem(uint64_t vm_id = 0) const noexcept {
                return _quota.has_retained(vm_id);
            }
            [[nodiscard]] size_t active_mem_count(uint64_t vm_id = 0) const noexcept {
                return _quota.active_count(vm_id);
            }
            [[nodiscard]] q_stats mem_stats(uint64_t vm_id = 0) const noexcept { return _quota.stats(vm_id); }
            [[nodiscard]] syle::domain::mapping_policy mem_policy(uint64_t vm_id) noexcept {
                return _quota.policy(vm_id);
            }
            [[nodiscard]] uint64_t open_mem_space(uint64_t owner) noexcept { return _quota.open_space(owner); }
            void close_mem_space(uint64_t epoch) noexcept { _quota.close_space(epoch); }
            [[nodiscard]] bool mem_window_allows(uint64_t epoch, uint64_t gpa, uint64_t hpa, uint64_t size,
                                                 uint8_t perm, uint8_t cache) const noexcept {
                return _quota.window_allows(epoch, gpa, hpa, size, perm, cache);
            }
            [[nodiscard]] bool authorize_mem(uint64_t owner, const mem_grant &g, uint64_t gpa,
                                             uint8_t permissions, uint8_t cache) noexcept {
                return _quota.authorize(owner, g, gpa, permissions, cache);
            }
            [[nodiscard]] bool share_mem(uint64_t owner, const mem_grant &g, uint64_t recipient, uint64_t gpa,
                                         uint8_t permissions) noexcept {
                return _quota.share(owner, g, recipient, gpa, permissions);
            }

            // ---------------- 受控宿主机 PCI 清单与按槽设备准入/吊销门面 ----------------
            [[nodiscard]] bool bind_dev_backend(const dev_backend_ops &ops, void *ctx) noexcept {
                return _admit.bind_backend(ops, ctx);
            }
            [[nodiscard]] bool register_pci_inventory(const dev_desc *devs, unsigned cnt) noexcept {
                return _admit.reg(devs, cnt);
            }
            [[nodiscard]] bool register_pci_from_krnl(const krnl::dev::pci::desc *descs, unsigned cnt, bool has_boot,
                                                      krnl::dev::pci::bdf boot_bdf,
                                                      admit::host_resv_fn host_resv_probe = nullptr,
                                                      unsigned max_devs = admit::kMaxGuestSlots,
                                                      unsigned max_irqs = admit::kDefaultMaxIrqs) noexcept {
                return _admit.reg_from_krnl(descs, cnt, has_boot, boot_bdf, host_resv_probe, max_devs, max_irqs);
            }
            [[nodiscard]] size_t registered_pci_count() const noexcept { return _admit.registered_count(); }
            [[nodiscard]] bool can_assign_dev(uint64_t vm_id, uint16_t bdf) const noexcept {
                return _admit.can_assign(vm_id, bdf);
            }
            [[nodiscard]] bool dev_owner(uint16_t bdf, uint64_t &vm_id_out) const noexcept {
                return _admit.has_owner(bdf, vm_id_out);
            }
            [[nodiscard]] bool assign_dev(uint64_t vm_id, uint16_t bdf, pt_grant &out) noexcept {
                return _admit.assign(vm_id, bdf, out);
            }
            [[nodiscard]] bool try_revoke_dev(uint64_t vm_id, pt_grant &g) noexcept {
                return _admit.try_revoke(vm_id, g);
            }
            [[nodiscard]] bool reap_devs(uint64_t vm_id) noexcept { return _admit.reap(vm_id); }
            [[nodiscard]] bool has_retained_devs(uint64_t vm_id = 0) const noexcept {
                return _admit.has_retained(vm_id);
            }
            [[nodiscard]] size_t assigned_dev_count(uint64_t vm_id = 0) const noexcept {
                return _admit.assigned_count(vm_id);
            }
            [[nodiscard]] q_stats dev_stats(uint64_t vm_id = 0) const noexcept { return _admit.stats(vm_id); }

            // ---------------- 纯策略物理核波次调度门面 ----------------
            [[nodiscard]] static constexpr sched::plan plan_waves(unsigned hosts,
                                                                  const unsigned (&width)[sched::slots],
                                                                  unsigned runnable, unsigned fixed, unsigned turn,
                                                                  const unsigned *pinned_base = nullptr) noexcept {
                return sched::schedule_runtime(hosts, width, runnable, fixed, turn, pinned_base);
            }

            // ---------------- 主槽位（slot 0）便捷转发接口 ----------------
            [[nodiscard]] uint64_t vm_id() const noexcept { return _slots[0].vm_id(); }
            void configure_slot(slot_policy policy) noexcept { _slots[0].configure_slot(policy); }
            [[nodiscard]] const slot_policy &policy_config() const noexcept { return _slots[0].policy_config(); }
            [[nodiscard]] bool initialize(uint64_t owner, const guest_backend *backend, void *ctx,
                                          const hv_instance_resources *res, void *res_ctx,
                                          width_admission admit = nullptr) noexcept {
                return _slots[0].initialize(owner, backend, ctx, res, res_ctx, admit);
            }
            [[nodiscard]] int64_t enable() noexcept { return _slots[0].enable(); }
            [[nodiscard]] int64_t disable() noexcept { return _slots[0].disable(); }
            [[nodiscard]] int64_t shutdown() noexcept { return _slots[0].shutdown(); }
            [[nodiscard]] int64_t call(uint64_t owner, uint64_t operation, uint64_t handle,
                                       uint64_t argument) noexcept {
                return _slots[0].call(owner, operation, handle, argument);
            }
            [[nodiscard]] int64_t exit_manager() noexcept { return _slots[0].exit_manager(); }
            [[nodiscard]] bool powered_off() const noexcept { return _slots[0].powered_off(); }
            [[nodiscard]] syle_guest_state state() const noexcept { return _slots[0].state(); }
            [[nodiscard]] uint64_t handle() const noexcept { return _slots[0].handle(); }
            [[nodiscard]] uint64_t generation() const noexcept { return _slots[0].generation(); }
            [[nodiscard]] hv_instance_phase phase() const noexcept { return _slots[0].phase(); }
            [[nodiscard]] uint64_t running_handle() const noexcept { return _slots[0].running_handle(); }
            [[nodiscard]] bool register_service(const hv_instance_service *svc, void *ctx,
                                                const void **hv_identity) noexcept {
                return _slots[0].register_service(svc, ctx, hv_identity);
            }
            [[nodiscard]] bool can_bind_memory(bool fresh) const noexcept { return _slots[0].can_bind_memory(fresh); }
            [[nodiscard]] void *memory_owner(const void *expected_tag) const noexcept {
                return _slots[0].memory_owner(expected_tag);
            }
            [[nodiscard]] syle::vmem *attach_memory(syle::domain::slat_view mmu, const void *machine,
                                                    const hv_instance_service *svc, memory_binding_hooks hooks,
                                                    const void **provider) noexcept {
                return _slots[0].attach_memory(mmu, machine, svc, hooks, provider);
            }
            [[nodiscard]] bool rebind_memory_service(const hv_instance_service *svc, const void *tag, void *ctx,
                                                     const void **provider) noexcept {
                return _slots[0].rebind_memory_service(svc, tag, ctx, provider);
            }
            [[nodiscard]] bool detach_memory(const void *tag) noexcept { return _slots[0].detach_memory(tag); }
            [[nodiscard]] syle::vcpu *cpu(unsigned id) noexcept { return _slots[0].cpu(id); }
            [[nodiscard]] syle::vcpu *create_cpu(unsigned id, syle::vp &hw) noexcept {
                return _slots[0].create_cpu(id, hw);
            }
            [[nodiscard]] bool destroy_cpu(unsigned id) noexcept { return _slots[0].destroy_cpu(id); }
            void tick_timers(uint64_t now_ns) noexcept { _slots[0].tick_timers(now_ns); }
            [[nodiscard]] bool tick_timers() noexcept { return _slots[0].tick_timers(); }
            [[nodiscard]] syle::vm::run_choice next_run_cpu() noexcept { return _slots[0].next_run_cpu(); }
            void request_cpu_stop() noexcept { _slots[0].request_cpu_stop(); }
            [[nodiscard]] bool cpu_stop_acknowledged() const noexcept { return _slots[0].cpu_stop_acknowledged(); }
            [[nodiscard]] syle::vm::run_result run_cpu(unsigned id, uint32_t pcpu_id,
                                                       syle::hv_exit &legacy_exit) noexcept {
                return _slots[0].run_cpu(id, pcpu_id, legacy_exit);
            }
            [[nodiscard]] syle::vm &guest_vm() noexcept { return _slots[0].guest_vm(); }
            [[nodiscard]] bool operational() const noexcept { return _slots[0].operational(); }
            [[nodiscard]] syle::exit_act step_cpu(unsigned id, uint32_t pcpu_id,
                                                  syle::hv_exit &out_exit) noexcept {
                return _slots[0].step_cpu(id, pcpu_id, out_exit);
            }
            [[nodiscard]] syle::vmem *memory() noexcept { return _slots[0].memory(); }
            [[nodiscard]] const syle::domain *owner_domain() const noexcept { return _slots[0].owner_domain(); }
            [[nodiscard]] const syle::virq &irq() const noexcept { return _slots[0].irq(); }
            [[nodiscard]] bool inject_msi(uint32_t dst_vcpu, uint8_t vec) noexcept {
                return _slots[0].inject_msi(dst_vcpu, vec);
            }
            [[nodiscard]] const syle::vclock &clock() const noexcept { return _slots[0].clock(); }
            [[nodiscard]] syle::pt_bar_routes &guest_bar_routes() noexcept { return _slots[0].guest_bar_routes(); }
            [[nodiscard]] syle::bus &bus_devs() noexcept { return _slots[0].bus_devs(); }
            [[nodiscard]] syle::hv &arch() noexcept { return _slots[0].arch(); }
            template <class Backend>
            [[nodiscard]] syle::hv_status init_hv_backend(const syle::host_ops &ops) noexcept {
                return _slots[0].init_hv_backend<Backend>(ops);
            }
            [[nodiscard]] syle::hv_status shutdown_hv_backend() noexcept { return _slots[0].shutdown_hv_backend(); }
            [[nodiscard]] bool bind_vm_host_ops(const syle::vm_host_ops &ops) noexcept {
                return _slots[0].bind_vm_host_ops(ops);
            }
            [[nodiscard]] bool bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
                return _slots[0].bind_clock(ctx, sample_ns);
            }
            [[nodiscard]] bool bind_clock_sampler(syle::vclock::sample_fn sampler, void *ctx,
                                                  bool freeze_on_pause = true) noexcept {
                return _slots[0].bind_clock_sampler(sampler, ctx, freeze_on_pause);
            }
            [[nodiscard]] bool clock_now_ns(uint64_t &out) const noexcept { return _slots[0].clock_now_ns(out); }
            [[nodiscard]] bool unbind_devices() noexcept { return _slots[0].unbind_devices(); }

        private:
            struct round_step {
                slot *machine{};
                uint64_t handle{};
                uint64_t operation{};
                int64_t result{};
                bool claimed{};
                bool duplicate{};

                static bool run(void *context) noexcept;
            };

            struct group_guard {
                mgr &self;
                const bool acquired;
                const bool ready;

                explicit group_guard(mgr &m) noexcept
                    : self(m),
                      acquired(!__atomic_exchange_n(&m._group_busy, true, __ATOMIC_ACQ_REL)),
                      ready(acquired && (!m._exec_drain || m._exec_drain(m._exec_context))) {}

                ~group_guard() noexcept {
                    if (acquired)
                        __atomic_store_n(&self._group_busy, false, __ATOMIC_RELEASE);
                }

                group_guard(const group_guard &) = delete;
                group_guard &operator=(const group_guard &) = delete;
            };

            [[nodiscard]] bool group_closed() const noexcept;
            [[nodiscard]] bool group_draining() const noexcept;
            [[nodiscard]] bool group_enabled() const noexcept;
            [[nodiscard]] bool group_all_disabled() const noexcept;
            [[nodiscard]] bool install_executor(pool_executor pool, round_executor legacy, void *context,
                                                bool (*drain)(void *) noexcept) noexcept;
            [[nodiscard]] int64_t group_disable_locked() noexcept;
            [[nodiscard]] int64_t group_enable_locked() noexcept;
            [[nodiscard]] int64_t group_exit_locked() noexcept;
            [[nodiscard]] int64_t group_dispatch_locked(unsigned mask) noexcept;
            [[nodiscard]] int64_t group_round_pool_locked(uint64_t handle, uint64_t mask) noexcept;
            [[nodiscard]] int64_t group_round_locked(uint64_t primary, uint64_t secondary) noexcept;
            [[nodiscard]] int64_t group_call_locked(uint64_t op, uint64_t handle, uint64_t argument) noexcept;

            quota _quota{};
            admit _admit{};
            slot _slots[kMaxSlots];

            bool _group_busy{};
            bool _prepare_lock{};
            unsigned _registered{};
            slot *_preparing_slot{};
            pool_executor _execute{};
            void *_arguments[kMaxSlots]{};
            round_executor _legacy{};
            bool _secondary_first{};
            void *_exec_context{};
            bool (*_exec_drain)(void *) noexcept {};
            round_step _steps[kMaxSlots]{};
    };

    inline bool mgr::slot::set_budget(uint64_t limit_bytes) noexcept {
        return _owner && _owner->set_vm_budget(_vm_id, limit_bytes);
    }

    inline bool mgr::slot::alloc_mem(uint64_t sz, uint32_t flags, mem_grant &out) noexcept {
        return _owner && _owner->alloc_mem(_vm_id, sz, flags, out);
    }

    inline bool mgr::slot::try_free_mem(mem_grant &g) noexcept {
        return _owner && _owner->try_free_mem(_vm_id, g);
    }

    inline bool mgr::slot::reap_mem() noexcept {
        return _owner && _owner->reap_mem(_vm_id);
    }

    inline bool mgr::slot::has_retained_mem() const noexcept {
        return _owner && _owner->has_retained_mem(_vm_id);
    }

    inline syle::domain::mapping_policy mgr::slot::mem_policy() noexcept {
        return _owner->mem_policy(_vm_id);
    }

    inline bool mgr::slot::authorize_mem(const mem_grant &g, uint64_t gpa, uint8_t permissions,
                                         uint8_t cache) noexcept {
        return _owner && _owner->authorize_mem(_vm_id, g, gpa, permissions, cache);
    }

    inline bool mgr::slot::share_mem(const mem_grant &g, uint64_t recipient_vm_id, uint64_t gpa,
                                     uint8_t permissions) noexcept {
        return _owner && _owner->share_mem(_vm_id, g, recipient_vm_id, gpa, permissions);
    }

    inline bool mgr::slot::can_assign_dev(uint16_t bdf) const noexcept {
        return _owner && _owner->can_assign_dev(_vm_id, bdf);
    }

    inline bool mgr::slot::assign_dev(uint16_t bdf, pt_grant &out) noexcept {
        return _owner && _owner->assign_dev(_vm_id, bdf, out);
    }

    inline bool mgr::slot::try_revoke_dev(pt_grant &g) noexcept {
        return _owner && _owner->try_revoke_dev(_vm_id, g);
    }

    inline bool mgr::slot::reap_devs() noexcept {
        return _owner && _owner->reap_devs(_vm_id);
    }

    inline bool mgr::slot::has_retained_devs() const noexcept {
        return _owner && _owner->has_retained_devs(_vm_id);
    }

    inline size_t mgr::slot::assigned_dev_count() const noexcept {
        return _owner ? _owner->assigned_dev_count(_vm_id) : 0u;
    }

    using vm_slot = mgr::slot;

    // 获取全局唯一 VMM 控制面协调器实例。
    [[nodiscard]] mgr &management() noexcept;

    // 一次性引导注册到宿主全局 VMM 控制面；返回对应槽位非拥有指针，重复注册或已关闭返回 nullptr。
    [[nodiscard]] mgr::slot *register_machine(const guest_backend &backend, void *context,
                                              const hv_instance_resources &resources, void *resource_context,
                                              width_admission admit = nullptr) noexcept;

    [[nodiscard]] mgr::slot *register_secondary(const guest_backend &backend, void *context,
                                                const hv_instance_resources &resources, void *resource_context,
                                                width_admission admit = nullptr) noexcept;

    [[nodiscard]] mgr::slot *register_tertiary(const guest_backend &backend, void *context,
                                               const hv_instance_resources &resources, void *resource_context,
                                               width_admission admit = nullptr) noexcept;

    [[nodiscard]] bool register_pool_executor(pool_executor execute, void *context,
                                              bool (*drain)(void *) noexcept) noexcept;

    [[nodiscard]] bool register_round_executor(round_executor execute, void *context,
                                               bool (*drain)(void *) noexcept = nullptr) noexcept;

}  // namespace vmm

#endif /* SYLE_VMM_MGR_HPP */
