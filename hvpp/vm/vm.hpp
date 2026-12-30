#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include <syle/guest_control.h>

#include "bus.hpp"
#include "devices/pt_bar_routes.hpp"
#include "../support/object_slot.hpp"
#include "../support/runtime_gate.hpp"
#include "plat_conf.h"
#include "scheduler.hpp"
#include "vclock.hpp"
#include "irq/virq.hpp"
#include "vcpu/vcpu.hpp"
#include "vmem/vmem.hpp"
#include "vm_host_ops.hpp"

namespace syle {

    class vm;

    namespace detail {
        struct domain_borrow_access final {
            private:
                friend class ::syle::vm;
                using turn = domain::turn;
                using group_turn = domain::group_turn;

                [[nodiscard]] static aperture_gate &membership_gate(const domain &d) noexcept {
                    return d.membership_gate();
                }
                [[nodiscard]] static vp *cpu_locked(domain &d, uint32_t id) noexcept {
                    return d.cpu_locked(id);
                }
                [[nodiscard]] static bool borrowed_by_locked(const domain &d, const void *token) noexcept {
                    return d.borrowed_by_locked(token);
                }
                [[nodiscard]] static bool owns_member_locked(const domain &d, const vp &member) noexcept {
                    return d.owns_member_locked(member);
                }
                [[nodiscard]] static bool admitted_member_locked(const domain &d, const vp &member) noexcept {
                    return d.admitted_member_locked(member);
                }
                [[nodiscard]] static hv_status borrow_memory_locked(domain &d, const void *token,
                                                                    const hv *expected_owner,
                                                                    domain::slat_view &out,
                                                                    bool breakpoint_client) noexcept {
                    return d.borrow_memory_locked(token, expected_owner, out, breakpoint_client);
                }
                [[nodiscard]] static bool return_memory_locked(domain &d, const void *token) noexcept {
                    return d.return_memory_locked(token);
                }
                [[nodiscard]] static bool attach_cpu_locked(domain &d, const void *token, uint32_t id,
                                                            const vp &member) noexcept {
                    return d.attach_cpu_locked(token, id, member);
                }
                [[nodiscard]] static bool detach_cpu_locked(domain &d, const void *token, uint32_t id,
                                                            const vp &member) noexcept {
                    return d.detach_cpu_locked(token, id, member);
                }
                [[nodiscard]] static bool sole_attached_locked(domain &d, const void *token, uint32_t id,
                                                               const vp &member) noexcept {
                    return d.sole_attached_locked(token, id, member);
                }
                static void request_turn_stop(domain &d) noexcept { d.request_turn_stop(); }
                [[nodiscard]] static bool turn_stop_acknowledged(const domain &d) noexcept {
                    return d.turn_stop_acknowledged();
                }
                [[nodiscard]] static bool resume_turns(domain &d) noexcept { return d.resume_turns(); }
        };
    }  // namespace detail

    // 单 VM 装配与执行机制容器：仅负责 vCPU、vmem、vclock、virq、bus 与设备路由，
    // 不持有公开 VM 生命周期状态机，也不反向耦合 vmm::mgr。
    class vm final {
        public:
            enum class resume_status : uint8_t {
                ok = 0,
                busy = 1,
                failed = 2,
            };

            vm() noexcept = default;
            ~vm() noexcept;
            vm(const vm &) = delete;
            vm &operator=(const vm &) = delete;
            vm(vm &&) = delete;
            vm &operator=(vm &&) = delete;

            [[nodiscard]] vcpu *cpu(unsigned id) noexcept {
                return id < SYLE_GUEST_MAX_VCPUS ? _cpus[id].get() : nullptr;
            }

            [[nodiscard]] const vcpu *cpu(unsigned id) const noexcept {
                return id < SYLE_GUEST_MAX_VCPUS ? _cpus[id].get() : nullptr;
            }

            [[nodiscard]] bool has_any_cpu() const noexcept {
                for (const auto &slot : _cpus)
                    if (slot.get())
                        return true;
                return false;
            }

            [[nodiscard]] vcpu *create_cpu(unsigned id, vp &hw) noexcept;
            [[nodiscard]] bool destroy_cpu(unsigned id) noexcept;

            enum class static_mmio_status : uint8_t { unavailable, failed, ok };

            class static_mmio_access final {
                public:
                    static_mmio_access(const static_mmio_access &) = delete;
                    static_mmio_access &operator=(const static_mmio_access &) = delete;

                    // Dispatch at most once to the already resolved device.
                    [[nodiscard]] bool transfer(uint64_t &value) noexcept;

                private:
                    friend class vm;
                    static_mmio_access(const bus::mmio_entry &route, uint64_t gpa, uint8_t width,
                                       bool write) noexcept : _route(route), _gpa(gpa), _width(width), _write(write) {}
                    const bus::mmio_entry &_route;
                    uint64_t _gpa;
                    uint8_t _width;
                    bool _write, _attempted{}, _success{};
            };

            /* Caller owns the serialized vCPU step and must finish its CPU
             * and device transaction inside body. No device/route handle is
             * valid after return. The VM route and domain membership remain
             * held through body; lifecycle changes return busy, not wait.
             * failed never authorizes a retry/fallback. */
            [[nodiscard]] static_mmio_status with_static_mmio(const vp &member, uint64_t gpa,
                                                               uint8_t width, bool write, void *ctx,
                                                               bool (*body)(void *, static_mmio_access &) noexcept) noexcept;

            void tick_timers(uint64_t now_ns) noexcept;
            struct run_result {
                    uint32_t source_cpu{UINT32_MAX};
                    exit_act action{exit_act::fault};
            };

            // One selected vCPU turn, including its synchronous device
            // completion. START/STEP must never loop on a new hardware entry.
            [[nodiscard]] run_result run(unsigned id, uint32_t pcpu_id, hv_exit &legacy_exit) noexcept;
            [[nodiscard]] hv_status migrate_cpu(unsigned id, uint32_t target_pcpu) noexcept;
            class parallel_round final {
                public:
                    parallel_round(vm &owner, uint32_t cpu_mask) noexcept;
                    ~parallel_round() noexcept = default;
                    parallel_round(const parallel_round &) = delete;
                    parallel_round &operator=(const parallel_round &) = delete;
                    [[nodiscard]] hv_status status() const noexcept { return _status; }
                    [[nodiscard]] uint32_t mask() const noexcept { return _mask; }
                private:
                    friend class vm;
                    detail::aperture_borrow _run_owner;
                    detail::aperture_edit _membership;
                    detail::domain_borrow_access::group_turn _group;
                    uint32_t _mask{};
                    hv_status _status{hv_status::invalid_state};
            };
            [[nodiscard]] run_result run_in_round(const parallel_round &round, unsigned id, uint32_t pcpu_id,
                                                  hv_exit &legacy_exit, const vcpu::step_hooks &hooks) noexcept;
            [[nodiscard]] bool cpu_runnable(uint32_t id) const noexcept;
            struct run_choice {
                    hv_status status{hv_status::invalid_state};
                    uint32_t cpu{UINT32_MAX};
            };
            [[nodiscard]] run_choice next_run_cpu() noexcept;
            void request_cpu_stop() noexcept;
            [[nodiscard]] bool cpu_stop_acknowledged() const noexcept;
            [[nodiscard]] exit_act step_cpu(unsigned id, uint32_t pcpu_id, hv_exit &out_exit) noexcept {
                return run(id, pcpu_id, out_exit).action;
            }

            [[nodiscard]] bool bind_memory(domain::slat_view mmu, const void *machine) noexcept {
                detail::aperture_edit edit(&_aperture_gate);
                if (!edit || _memory.get() || !mmu.bound() || !machine || !_runtime.closed_and_drained())
                    return false;
                _memory.construct(mmu, _regions, 512, machine)._aperture = &_aperture_gate;
                return true;
            }

            [[nodiscard]] bool bind_memory(syle::domain &domain, const void *machine) noexcept {
                return bind_managed_memory(domain, machine, nullptr);
            }

            [[nodiscard]] bool bind_managed_memory(syle::domain &domain, const void *machine,
                                                   const hv *expected_owner, bool breakpoint_client = false) noexcept;

            // Only an explicit C++ execution loop that handles breakpoint
            // and retry actions may opt in; standard VMM/Mach binding does not.
            [[nodiscard]] bool bind_memory_for_breakpoints(syle::domain &domain, const void *machine) noexcept {
                return bind_managed_memory(domain, machine, nullptr, true);
            }

            [[nodiscard]] bool unbind_memory() noexcept;
            [[nodiscard]] vmem *memory() noexcept { return _memory.get(); }
            [[nodiscard]] const vmem *memory() const noexcept { return _memory.get(); }
            [[nodiscard]] virq &irq() noexcept { return _irq; }
            [[nodiscard]] const virq &irq() const noexcept { return _irq; }
            [[nodiscard]] vclock &clock() noexcept { return _clock; }
            [[nodiscard]] const vclock &clock() const noexcept { return _clock; }
            [[nodiscard]] vm_scheduler &scheduler() noexcept { return _scheduler; }
            [[nodiscard]] bus &dev_bus() noexcept { return _bus; }
            [[nodiscard]] pt_bar_routes &guest_bar_routes() noexcept { return _pt_bars; }
            [[nodiscard]] bus &devs() noexcept { return _bus; }
            [[nodiscard]] bool set_platform_config(const vm_devices::plat_conf &cfg) noexcept;
            [[nodiscard]] const vm_devices::plat_conf &platform_config() const noexcept { return _platform; }

            [[nodiscard]] bool bind_host_ops(const vm_host_ops &ops) noexcept;
            [[nodiscard]] bool bind_clock_sampler(vclock::sample_fn sampler, void *ctx,
                                                  bool freeze_on_pause = true) noexcept;
            [[nodiscard]] bool bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept;
            [[nodiscard]] bool unbind_devices() noexcept;

            // 供控制面（vmm::mgr）驱动的纯机制接口，不包含生命周期状态机策略。
            [[nodiscard]] detail::aperture_edit acquire_aperture_edit(bool engage = true) noexcept {
                return detail::aperture_edit(engage ? &_aperture_gate : nullptr);
            }
            void reset_irq_topology() noexcept;
            [[nodiscard]] resume_status resume_for_start() noexcept;
            [[nodiscard]] bool any_cpu_stopped() const noexcept;
            [[nodiscard]] bool pause_clock_for_stop() noexcept;
            [[nodiscard]] bool close_runtime_gate() noexcept;
            [[nodiscard]] bool pt_bars_empty() const noexcept { return _pt_bars.empty(); }
            void reset_after_release() noexcept;
            [[nodiscard]] bool try_close_devices() noexcept;
            void set_running(bool active) noexcept { _running = active; }
            [[nodiscard]] bool running() const noexcept { return _running; }

        private:
            struct c_clock_adapter {
                    void *ctx{};
                    bool (*sample_ns)(void *, uint64_t *){};
            };

            void apply_host_ops_to_cpu(vcpu &vc) const noexcept;
            static bool sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept;
            static bool dispatch_ipi_thunk(void *raw, const vcpu &source, uint32_t dest_id,
                                           hv_ipi_mode mode, uint8_t vec) noexcept;
            bool teardown_owned_devices() noexcept;

            // Serializes the selected foreground run and its device effects
            // with CPU wrapper admission/removal. Different from bus topology.
            detail::aperture_gate _run_gate{};
            detail::aperture_gate _aperture_gate{};
            detail::runtime_gate _runtime{};
            detail::object_slot<vcpu> _cpus[SYLE_GUEST_MAX_VCPUS];
            region_slot _regions[512]{};
            domain *_domain{};
            detail::object_slot<vmem> _memory;
            virq _irq{};
            vclock _clock{};
            c_clock_adapter _clock_adapter{};
            vm_host_ops _host_ops{};
            bool _host_ops_bound{};
            bool _clock_binding{};
            bool _running{};
            vm_scheduler _scheduler{};
            vm_devices::plat_conf _platform{};
            bus _bus{_aperture_gate};
            pt_bar_routes _pt_bars{_bus};
    };

}  // namespace syle
#endif
