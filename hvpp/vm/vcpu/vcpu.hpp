#ifndef SYLE_VM_VCPU_HPP
#define SYLE_VM_VCPU_HPP
#include "../../hv/hv.hpp"
#include "../../hv/hvcpu.hpp"
#include "../exit_dispatch.h"
#include "../vmem/vmem.hpp"
#include "cpu_model.hpp"
#include "exc_unit.hpp"
#include "idle_pol.hpp"
#include "state.h"

struct guest_apic;

namespace syle {
    class bus;
    class vlapic;
    class vm;

    enum class cpu_role : uint8_t { bsp, ap };
    enum class exit_act : uint8_t { cont, halt, stop, fault };
    /* One logical CPU bound to one stable hardware bank. Management binds/closes
     * only with execution excluded. stop requests may arrive while run is active;
     * they prevent the next entry, but do not synthesize a hardware VM exit. */
    struct vcpu_run_result {
            lvs_result status{LVS_BAD_STATE};
            vm_exit_info exit{};
    };

    class vcpu final {
        public:
            enum class exec_state : uint8_t {
                idle = 0,
                running = 1,
                stopping = 2,
                stopped = 3,
                failed = 4,
                failing = 5,  // Failure latched, but the owning run() has not returned.
            };

            using executor = hvcpu::executor;

            vcpu(unsigned id, lvs_state &bank, const vmem *memory = nullptr) noexcept
                : _id(id), _bank(&bank), _fallback_hardware(&bank), _hardware(&_fallback_hardware),
                  _state(*_hardware), _memory(memory), _role(id ? cpu_role::ap : cpu_role::bsp) {
                if (!bank.ready || bank.host_dirty || bank.execution)
                    __builtin_trap();
                bank.execution = this;
            }

            ~vcpu() noexcept {
                if (_bank)
                    __builtin_trap();
            }

            vcpu(const vcpu &) = delete;
            vcpu &operator=(const vcpu &) = delete;

            // Unified logical startup; machine adapters still own hardware reset/retirement.
            [[nodiscard]] bool init(uint32_t id, cpu_role role) noexcept;
            [[nodiscard]] bool rst_init() noexcept;
            [[nodiscard]] bool sipi(uint8_t vec) noexcept;
            [[nodiscard]] bool prep_entry() noexcept;
            [[nodiscard]] exit_act on_exit(const vm_exit_info &ex, bus &b) noexcept;
            void tick_timer(uint64_t now) noexcept;
            cpu_role role() const noexcept { return _role; }
            bool halted() const noexcept { return _halted || _wait_sipi; }

            cpu_state *state() noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty ? &_state
                                                                                                          : nullptr;
            }

            /* Borrowed controller. Its owner must outlive the binding, and serialize
             * interrupt operations with guest entry/exit. nullptr unbinds it. */
            [[nodiscard]] cpu_model &model() noexcept { return _model; }
            [[nodiscard]] const cpu_model &model() const noexcept { return _model; }
            [[nodiscard]] exc_unit &exc() noexcept { return _exc; }
            [[nodiscard]] const exc_unit &exc() const noexcept { return _exc; }
            [[nodiscard]] idle_pol &idle() noexcept { return _idle; }
            [[nodiscard]] const idle_pol &idle() const noexcept { return _idle; }

            bool bind_vlapic(vlapic *apic) noexcept {
                const auto s = load_state();
                if (!_bank || (s != exec_state::idle && s != exec_state::stopped) || _bank->host_dirty)
                    return false;
                _vlapic = apic;
                return true;
            }
            [[nodiscard]] vlapic *lapic() noexcept { return _vlapic; }
            [[nodiscard]] const vlapic *lapic() const noexcept { return _vlapic; }

            bool bind_interrupt_controller(guest_apic *apic) noexcept;
            bool has_interrupt_controller() const noexcept;

            /* Reset the existing local-controller profile at a sampled clock time.
             * enabled controls SVR software enable, not APIC-base relocation. */
            bool configure_interrupts(uint64_t now, bool x2apic, bool enabled = false) noexcept;
            bool deliver_irq(uint8_t vector, bool level = false) noexcept;
            bool service_interrupt_timer(uint64_t now) noexcept;
            bool poll_pending_irq(uint8_t *vector_out) const noexcept;
            bool acknowledge_irq(uint8_t vector) noexcept;

            struct irq_effect {
                    bool eoi, level;
                    uint8_t vector;
            };

            /* Uses the last sampled time. Advance it with service_interrupt_timer.
             * Level EOI needs an effect receiver; otherwise writes fail without mutation. */
            bool access_apic_mmio(uint32_t offset, unsigned width, bool write, uint64_t *value,
                                   irq_effect *effect = nullptr) noexcept;
            bool access_apic_msr(uint32_t msr, bool write, uint64_t *value,
                                  irq_effect *effect = nullptr) noexcept;

            unsigned id() const noexcept {
                return _id;
            }

            [[nodiscard]] hv_status attach_hv(hv &host, hvmem &mem) noexcept {
                const auto s = load_state();
                if (!_bank || (s != exec_state::idle && s != exec_state::stopped) || _bank->host_dirty ||
                    _hw_slot.active() || !_state.valid() || _state.pending())
                    return hv_status::invalid_state;
                const auto st = host.make_cpu(_hw_slot, _id, mem);
                if (st != hv_status::ok)
                    return st;
                if (!_hw_slot.cpu().attach_legacy_bank(_bank) || !_state.rebind_hardware(_hw_slot.cpu())) {
                    if (hv::destroy_cpu(_hw_slot, mem) != hv_status::ok)
                        __builtin_trap();
                    return hv_status::invalid_state;
                }
                _stage2_mem = &mem;
                _hardware = &_hw_slot.cpu();
                return hv_status::ok;
            }

            [[nodiscard]] bool has_hv_cpu() const noexcept {
                return _hw_slot.active();
            }

            [[nodiscard]] hvcpu *hv_cpu() noexcept {
                return _hw_slot.active() ? &_hw_slot.cpu() : nullptr;
            }

            [[nodiscard]] const hvcpu *hv_cpu() const noexcept {
                return _hw_slot.active() ? &_hw_slot.cpu() : nullptr;
            }

            [[nodiscard]] hv_status bind_pcpu(uint32_t pcpu_id) noexcept {
                if (!_hw_slot.active())
                    return hv_status::unsupported;
                const auto st = _hw_slot.cpu().bind_pcpu(pcpu_id);
                if (st == hv_status::ok)
                    _typed_bound_once = true;
                return st;
            }

            [[nodiscard]] hv_status unbind_pcpu() noexcept {
                if (!_hw_slot.active())
                    return hv_status::unsupported;
                return _hw_slot.cpu().unbind_pcpu();
            }

            [[nodiscard]] hv_status pin_pcpu(bool pinned) noexcept {
                if (!_hw_slot.active())
                    return hv_status::unsupported;
                return _hw_slot.cpu().pin_pcpu(pinned);
            }

            [[nodiscard]] bool pcpu_pinned() const noexcept {
                return _hw_slot.active() && _hw_slot.cpu().pcpu_pinned();
            }

            [[nodiscard]] uint64_t vmcs_pa() const noexcept {
                return _hw_slot.active() ? _hw_slot.cpu().vmcs_pa() : 0u;
            }

            [[nodiscard]] hv_status run_typed(hv_exit &out_exit) noexcept {
                out_exit = {};
                if (!_hw_slot.active())
                    return hv_status::unsupported;
                auto expected = static_cast<uint8_t>(exec_state::idle);
                if (!__atomic_compare_exchange_n(&_exec_state, &expected, static_cast<uint8_t>(exec_state::running),
                                                 false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    return hv_status::busy;
                }
                if (!_bank || !_bank->ready || !_bank->guest_valid || _bank->host_dirty) {
                    finish_execution(false);
                    return hv_status::invalid_state;
                }
                const auto st = _hardware->run(out_exit);
                if (st == hv_status::host_dirty)
                    _bank->host_dirty = true;
                const bool healthy = finish_execution(st == hv_status::hw_fault || st == hv_status::host_dirty);
                if (!healthy && st == hv_status::ok)
                    return hv_status::hw_fault;
                return st;
            }

            bool owns(const lvs_state *bank) const noexcept {
                return bank == _bank;
            }

            lvs_result run(const lvs_ops *ops, executor execute = nullptr, void *context = nullptr) noexcept {
                return run_impl(ops, execute, context, nullptr);
            }

            // Snapshot belongs to this entry; cpu_id identifies the logical vCPU.
            vcpu_run_result run_exit(uint32_t owner_cpu, const lvs_ops *ops, executor execute = nullptr,
                                     void *context = nullptr) noexcept {
                vcpu_run_result result;
                if (owner_cpu == UINT32_MAX)
                    return result;
                result.status = run_impl(ops, execute, context, &result.exit);
                if (result.status == LVS_EXIT)
                    result.exit.owner_cpu = owner_cpu;
                return result;
            }

        private:
            lvs_result run_impl(const lvs_ops *ops, executor execute, void *context, vm_exit_info *exit) noexcept {
                auto expected = static_cast<uint8_t>(exec_state::idle);
                if (!__atomic_compare_exchange_n(&_exec_state, &expected, static_cast<uint8_t>(exec_state::running),
                                                 false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    // Latch failure without losing the active execution ownership.
                    while (expected == static_cast<uint8_t>(exec_state::running) ||
                           expected == static_cast<uint8_t>(exec_state::stopping)) {
                        if (__atomic_compare_exchange_n(&_exec_state, &expected,
                                                        static_cast<uint8_t>(exec_state::failing), false,
                                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                            break;
                    }
                    return LVS_BAD_STATE;
                }
                if (_hw_slot.active() && _typed_bound_once && _hardware->bound_pcpu() < 0) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                const bool typed_active = _hw_slot.active() && _hardware->bound_pcpu() >= 0 && !execute;
                if (!_bank || (!typed_active && !ops) || !_bank->ready || !_bank->guest_valid || _bank->host_dirty) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                if (!entry_ready()) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                if (!stage_startup()) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                if (!_state.prepare()) {
                    finish_execution(true);
                    return LVS_BAD_STATE;
                }
                _startup_staged = false;
                _hardware->invalidate_exit();
                hv_exit typed_exit{};
                lvs_result result = LVS_BAD_STATE;
                bool used_typed_exit = false;
                if (typed_active) {
                    const auto xst = _hardware->sync_native_xcr0();
                    if (xst != hv_status::ok) {
                        used_typed_exit = true;
                        result = LVS_BAD_STATE;
                    } else {
                        const auto st = (ops && ops->enter) ? _hardware->run_with_enter(typed_exit, ops->enter)
                                                            : _hardware->run(typed_exit);
                        if (st == hv_status::unsupported && ops) {
                            result = _hardware->run_with(ops, execute, context);
                        } else {
                            used_typed_exit = true;
                            if (st == hv_status::host_dirty) {
                                _bank->host_dirty = true;
                                result = LVS_HOST_DIRTY;
                            } else {
                                result = (st == hv_status::ok)         ? LVS_EXIT
                                         : (st == hv_status::hw_fault) ? LVS_ENTRY_FAILED
                                                                       : LVS_BAD_STATE;
                            }
                        }
                    }
                } else {
                    result = _hardware->run_with(ops, execute, context);
                }
                vm_exit_info snapshot{};
                if (result == LVS_EXIT && exit) {
                    cpu_exit_snapshot raw{};
                    if (_hardware->read_exit(raw)) {
                        snapshot = {_id,        raw.reason,    raw.qualification, raw.rip,  raw.length,
                                    raw.gpa,    raw.gla,       raw.rflags,        raw.vmcs, raw.valid,
                                    UINT32_MAX, raw.vectoring, raw.interruption};
                    } else if (used_typed_exit) {
                        hv_gprs gprs{};
                        (void)_hardware->get_regs(gprs);
                        snapshot = {_id,
                                    typed_exit.raw_reason,
                                    typed_exit.qual,
                                    gprs.rip,
                                    typed_exit.insn_len,
                                    typed_exit.guest_phys,
                                    typed_exit.guest_linear,
                                    gprs.rflags,
                                    0u,
                                    CPU_EXIT_BASIC,
                                    UINT32_MAX,
                                    0u,
                                    0u};
                    } else {
                        result = LVS_BAD_STATE;
                    }
                }
                const bool reentered_failed = load_state() == exec_state::failing;
                _state.exited(result == LVS_EXIT && !reentered_failed);
                const bool healthy = finish_execution(result != LVS_EXIT);
                if (!healthy)
                    _state.exited(false);
                if (healthy && result == LVS_EXIT && exit)
                    *exit = snapshot;
                return !healthy && result == LVS_EXIT ? LVS_BAD_STATE : result;
            }

        public:
            bool bind_state(const cpu_state_binding &state) noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty &&
                       _entry_state.bind(state) && _hardware->bind_native(state.native, state.debug);
            }

            bool bind_architecture(const cpu_arch_backend &backend) noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty &&
                       !_state.pending() && _hardware->bind_architecture(backend);
            }

            void request_stop() noexcept {
                uint8_t cur = __atomic_load_n(&_exec_state, __ATOMIC_ACQUIRE);
                for (;;) {
                    if (cur == static_cast<uint8_t>(exec_state::idle)) {
                        if (__atomic_compare_exchange_n(&_exec_state, &cur, static_cast<uint8_t>(exec_state::stopped),
                                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                            return;
                        }
                    } else if (cur == static_cast<uint8_t>(exec_state::running)) {
                        if (__atomic_compare_exchange_n(&_exec_state, &cur, static_cast<uint8_t>(exec_state::stopping),
                                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                            return;
                        }
                    } else {
                        return;
                    }
                }
            }

            bool resume() noexcept {
                const auto state = load_state();
                if (state != exec_state::idle && state != exec_state::stopped)
                    return false;
                if (!_bank || !_entry_state.ready() || _bank->host_dirty || !_bank->guest_valid)
                    return false;
                uint8_t expected = static_cast<uint8_t>(exec_state::stopped);
                if (__atomic_compare_exchange_n(&_exec_state, &expected, static_cast<uint8_t>(exec_state::idle), false,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    return true;
                }
                return expected == static_cast<uint8_t>(exec_state::idle);
            }

            bool stopped() const noexcept {
                const auto s = load_state();
                return s == exec_state::stopped || s == exec_state::failed;
            }

            /* Caller has drained VMCS/remote execution and all callbacks. This method
             * verifies software ownership; it is not proof of hardware quiescence. */
            bool close() noexcept {
                if (!_bank)
                    return true;
                request_stop();
                const auto s = load_state();
                if (s == exec_state::running || s == exec_state::stopping || s == exec_state::failing ||
                    _bank->host_dirty || _bank->execution != this) {
                    return false;
                }
                if (_hw_slot.active()) {
                    if (!_stage2_mem || hv::destroy_cpu(_hw_slot, *_stage2_mem) != hv_status::ok)
                        return false;
                    _stage2_mem = nullptr;
                    _typed_bound_once = false;
                    _hardware = &_fallback_hardware;
                    _state.detach_hardware(_fallback_hardware);
                }
                _state.exited(false);
                _bank->execution = nullptr;
                _apic = nullptr;
                _vlapic = nullptr;
                _exc.reset();
                _idle.reset();
                _bank = nullptr;
                return true;
            }

        private:
            friend class vm;

            bool interrupt_accessible() const noexcept;
            bool can_ipi(uint8_t mode, uint8_t vector) const noexcept;
            bool receive_ipi(uint8_t mode, uint8_t vector) noexcept;
            vm_exit_action dispatch(const vm_exit_info &, bus &, bool *halt_exit = nullptr) noexcept;
            bool stage_startup() noexcept {
                if (!_startup_pending)
                    return true;
                if (!_state.stage_sipi(_startup_vec))
                    return false;
                _startup_pending = false;
                _startup_staged = true;
                return true;
            }
            bool entry_ready() const noexcept {
                if (!_bank || !_bank->ready || !_bank->guest_valid || _bank->host_dirty || !_entry_state.ready() ||
                    (_memory && !_memory->ready()) || _timer_failed)
                    return false;
                return !_logical_startup || (!_wait_sipi && !_halted);
            }

            exec_state load_state() const noexcept {
                return static_cast<exec_state>(__atomic_load_n(&_exec_state, __ATOMIC_ACQUIRE));
            }

            // Only the owning run() releases active execution. A remote stop can
            // race with this transition, but must never be overwritten or lost.
            bool finish_execution(bool failed) noexcept {
                uint8_t current = __atomic_load_n(&_exec_state, __ATOMIC_ACQUIRE);
                for (;;) {
                    const auto state = static_cast<exec_state>(current);
                    const bool poisoned = failed || state == exec_state::failing;
                    const auto next = poisoned                        ? exec_state::failed
                                      : state == exec_state::stopping ? exec_state::stopped
                                                                      : exec_state::idle;
                    if (__atomic_compare_exchange_n(&_exec_state, &current, static_cast<uint8_t>(next), false,
                                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                        return !poisoned;
                }
            }

            unsigned _id;
            lvs_state *_bank;
            hvcpu_slot _hw_slot{};
            hvmem *_stage2_mem{};
            hvcpu _fallback_hardware;
            hvcpu *_hardware;
            cpu_entry_state _entry_state;
            cpu_state _state;
            const vmem *_memory;
            guest_apic *_apic{};
            vlapic *_vlapic{};
            cpu_model _model{};
            exc_unit _exc{};
            idle_pol _idle{};
            cpu_role _role;
            bool _logical_startup{}, _wait_sipi{}, _halted{}, _halt_if{}, _timer_failed{};
            bool _startup_pending{}, _startup_staged{}, _typed_bound_once{};
            uint8_t _startup_vec{};
            uint8_t _exec_state{static_cast<uint8_t>(exec_state::idle)};
    };
}  // namespace syle
#endif
