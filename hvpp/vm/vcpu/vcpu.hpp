#ifndef SYLE_VM_VCPU_HPP
#define SYLE_VM_VCPU_HPP
#include "../../hv/hvcpu.hpp"
#include "../vmem/vmem.hpp"
#include "entry_state.hpp"
#include "cpu_state.hpp"
namespace syle {
/* One logical CPU bound to one stable hardware bank. Management binds/closes
 * only with execution excluded. stop requests may arrive while run is active;
 * they prevent the next entry, but do not synthesize a hardware VM exit. */
class vcpu final {
public:
    using executor = hvcpu::executor;
    vcpu(unsigned id, lvs_state& bank, const vmem* memory=nullptr) noexcept : _id(id), _bank(&bank), _hardware(&bank), _state(_hardware), _memory(memory) {
        if (!bank.ready || bank.host_dirty || bank.execution) __builtin_trap();
        bank.execution = this;
    }
    ~vcpu() noexcept { if (_bank) __builtin_trap(); }
    vcpu(const vcpu&) = delete;
    vcpu& operator=(const vcpu&) = delete;
    cpu_state* state() noexcept { return _bank&&!_busy&&!_failed&&!_bank->host_dirty ? &_state : nullptr; }
    unsigned id() const noexcept { return _id; }
    bool owns(const lvs_state* bank) const noexcept { return bank == _bank; }
    lvs_result run(const lvs_ops* ops, executor execute = nullptr, void* context = nullptr) noexcept {
        if (_busy) { _failed = true; return LVS_BAD_STATE; }
        if (!_bank || !ops || !_bank->ready || !_bank->guest_valid || _bank->host_dirty || _failed || __atomic_load_n(&_stopped, __ATOMIC_ACQUIRE)) return LVS_BAD_STATE;
        if (!_entry_state.ready() || (_memory && !_memory->ready())) return LVS_BAD_STATE;
        _busy = true;
        if (!_state.prepare()) {
            _failed = true;
            __atomic_store_n(&_stopped, true, __ATOMIC_RELEASE);
            _busy = false;
            return LVS_BAD_STATE;
        }
        const auto result = _hardware.run_with(ops, execute, context);
        _state.exited(result == LVS_EXIT && !_failed);
        if (result != LVS_EXIT) { _failed = true; __atomic_store_n(&_stopped, true, __ATOMIC_RELEASE); }
        _busy = false;
        return _failed && result == LVS_EXIT ? LVS_BAD_STATE : result;
    }
    bool bind_state(const cpu_state_binding& state) noexcept {
        return _bank&&!_busy&&!_failed&&!_bank->host_dirty&&_entry_state.bind(state)&&_hardware.bind_native(state.native,state.debug);
    }
    bool bind_architecture(const cpu_arch_backend& backend) noexcept {
        return _bank&&!_busy&&!_failed&&!_bank->host_dirty&&!_state.pending()&&_hardware.bind_architecture(backend);
    }
    void request_stop() noexcept { __atomic_store_n(&_stopped, true, __ATOMIC_RELEASE); }
    bool resume() noexcept {
        if (!_bank || _busy || _failed || !_entry_state.ready() || _bank->host_dirty || !_bank->guest_valid) return false;
        __atomic_store_n(&_stopped, false, __ATOMIC_RELEASE);
        return true;
    }
    bool stopped() const noexcept { return __atomic_load_n(&_stopped, __ATOMIC_ACQUIRE) && !_busy; }
    /* Caller has drained VMCS/remote execution and all callbacks. This method
     * verifies software ownership; it is not proof of hardware quiescence. */
    bool close() noexcept {
        if (!_bank) return true;
        request_stop();
        if (_busy || _bank->host_dirty || _bank->execution != this) return false;
        _state.exited(false);
        _bank->execution = nullptr;
        _bank = nullptr;
        return true;
    }
private:
    unsigned _id;
    lvs_state* _bank;
    hvcpu _hardware;
    cpu_entry_state _entry_state;
    cpu_state _state;
    const vmem* _memory;
    bool _stopped{};
    bool _busy{}, _failed{};
};
}
#endif
