#include "svm_nested_engine.hpp"

namespace syle::svm {

    bool nested_engine::is_msr_supported(uint32_t msr) noexcept {
        return msr == SYLE_SVM_MSR_VM_CR || msr == SYLE_SVM_MSR_VM_HSAVE_PA;
    }

    bool nested_engine::init(uint64_t max_physical_bits) noexcept {
        if (_tx.is_busy() || _tx.is_failed() || max_physical_bits < 36u || max_physical_bits > 52u)
            return false;
        _max_pa_mask = (UINT64_C(1) << max_physical_bits) - 1u;
        _vm_cr = 0;
        _hsave_pa = 0;
        _gif = true;
        _ready = true;
        _quiesced = false;
        _released = false;
        _tx.reset();
        return true;
    }

    nested_status nested_engine::handle_virt_exit(uint32_t cpu_id, uint32_t exit_code, uint64_t, uint32_t,
                                                  uint64_t, uint64_t) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return nested_status::fault;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return nested_status::fault;
        switch (exit_code) {
            case SYLE_SVM_EXIT_STGI:
                _gif = true;
                guard.commit();
                return nested_status::cont;
            case SYLE_SVM_EXIT_CLGI:
                _gif = false;
                guard.commit();
                return nested_status::cont;
            case SYLE_SVM_EXIT_VMRUN:
            case SYLE_SVM_EXIT_VMLOAD:
            case SYLE_SVM_EXIT_VMSAVE:
            case SYLE_SVM_EXIT_INVLPGA:
            case SYLE_SVM_EXIT_SKINIT:
                /* VMCB12->VMCB02 execution hooks attach here once native SVM host entry is enabled. */
                guard.commit();
                return nested_status::not_handled;
            default:
                guard.commit();
                return nested_status::not_handled;
        }
    }

    nested_status nested_engine::handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                 uint64_t &value) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return nested_status::fault;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return nested_status::fault;
        if (msr == SYLE_SVM_MSR_VM_CR) {
            if (!write) {
                value = _vm_cr;
                guard.commit();
                return nested_status::cont;
            }
            if ((_vm_cr & kVmCrLockBit) && ((value ^ _vm_cr) & (kVmCrLockBit | kVmCrSvmDisBit)))
                return nested_status::fault;
            _vm_cr = value & (kVmCrLockBit | kVmCrSvmDisBit | 0x7u);
            guard.commit();
            return nested_status::cont;
        }
        if (msr == SYLE_SVM_MSR_VM_HSAVE_PA) {
            if (!write) {
                value = _hsave_pa;
                guard.commit();
                return nested_status::cont;
            }
            if ((value & 0xfffu) || (value & ~_max_pa_mask))
                return nested_status::fault;
            _hsave_pa = value;
            guard.commit();
            return nested_status::cont;
        }
        guard.commit();
        return nested_status::not_handled;
    }

    nested_status nested_engine::run_slice(uint32_t cpu_id, uint64_t, uint64_t &consumed) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return nested_status::fault;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return nested_status::fault;
        consumed = 0;
        guard.commit();
        return nested_status::not_handled;
    }

    bool nested_engine::quiesce() noexcept {
        if (!_ready || _released)
            return false;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        _quiesced = true;
        return true;
    }

    bool nested_engine::release() noexcept {
        if (!_ready)
            return false;
        if (_released)
            return true;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        _hsave_pa = 0;
        _gif = true;
        _quiesced = true;
        _released = true;
        return true;
    }

}  // namespace syle::svm
