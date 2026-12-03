#ifndef SYLE_VM_VCPU_HPP
#define SYLE_VM_VCPU_HPP
#include "../../hv/hvcpu.hpp"
#include "../vmem/vmem.hpp"
#include "state.hpp"

namespace syle {
    /* One logical CPU bound to one stable hardware bank. Management binds/closes
     * only with execution excluded. stop requests may arrive while run is active;
     * they prevent the next entry, but do not synthesize a hardware VM exit. */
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
                : _id(id), _bank(&bank), _hardware(&bank), _state(_hardware), _memory(memory) {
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

            cpu_state *state() noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty ? &_state
                                                                                                          : nullptr;
            }

            unsigned id() const noexcept {
                return _id;
            }

            bool owns(const lvs_state *bank) const noexcept {
                return bank == _bank;
            }

            lvs_result run(const lvs_ops *ops, executor execute = nullptr, void *context = nullptr) noexcept {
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
                if (!_bank || !ops || !_bank->ready || !_bank->guest_valid || _bank->host_dirty) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                if (!_entry_state.ready() || (_memory && !_memory->ready())) {
                    finish_execution(false);
                    return LVS_BAD_STATE;
                }
                if (!_state.prepare()) {
                    finish_execution(true);
                    return LVS_BAD_STATE;
                }
                const auto result = _hardware.run_with(ops, execute, context);
                const bool reentered_failed = load_state() == exec_state::failing;
                _state.exited(result == LVS_EXIT && !reentered_failed);
                const bool healthy = finish_execution(result != LVS_EXIT);
                if (!healthy)
                    _state.exited(false);
                return !healthy && result == LVS_EXIT ? LVS_BAD_STATE : result;
            }

            bool bind_state(const cpu_state_binding &state) noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty &&
                       _entry_state.bind(state) && _hardware.bind_native(state.native, state.debug);
            }

            bool bind_architecture(const cpu_arch_backend &backend) noexcept {
                const auto s = load_state();
                return _bank && (s == exec_state::idle || s == exec_state::stopped) && !_bank->host_dirty &&
                       !_state.pending() && _hardware.bind_architecture(backend);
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
                _state.exited(false);
                _bank->execution = nullptr;
                _bank = nullptr;
                return true;
            }

        private:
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
            hvcpu _hardware;
            cpu_entry_state _entry_state;
            cpu_state _state;
            const vmem *_memory;
            uint8_t _exec_state{static_cast<uint8_t>(exec_state::idle)};
    };
}  // namespace syle
#endif
