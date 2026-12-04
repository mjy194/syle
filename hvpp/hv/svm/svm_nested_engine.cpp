#include "svm_nested_engine.hpp"

namespace syle::svm {

    namespace {

        bool ops_is_msr_supported(void *raw, uint32_t msr) {
            const auto *e = static_cast<const nested_engine *>(raw);
            return e && e->ready() && !e->released() && !e->failed() && nested_engine::is_msr_supported(msr);
        }

        syle_nested_status ops_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                           uint32_t insn_len, uint64_t qualification, uint64_t rflags) {
            auto *e = static_cast<nested_engine *>(raw);
            return e ? e->handle_virt_exit(cpu_id, reason, rip, insn_len, qualification, rflags) : SYLE_NESTED_FAULT;
        }

        syle_nested_status ops_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write, uint64_t *value) {
            auto *e = static_cast<nested_engine *>(raw);
            if (!e || !value)
                return SYLE_NESTED_FAULT;
            return e->handle_virt_msr(cpu_id, msr, write, *value);
        }

        syle_nested_status ops_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) {
            auto *e = static_cast<nested_engine *>(raw);
            if (!e)
                return SYLE_NESTED_FAULT;
            uint64_t local_consumed = 0;
            const syle_nested_status st = e->run_slice(cpu_id, budget, local_consumed);
            if (consumed)
                *consumed = local_consumed;
            return st;
        }

        bool ops_quiesce(void *raw) {
            auto *e = static_cast<nested_engine *>(raw);
            return e && e->quiesce();
        }

        bool ops_release(void *raw) {
            auto *e = static_cast<nested_engine *>(raw);
            return e && e->release();
        }

    }  // namespace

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

    syle_nested_ops nested_engine::ops() noexcept {
        return syle_nested_ops{
            this,
            ops_is_msr_supported,
            ops_handle_insn,
            ops_handle_msr,
            ops_enter_l2_slice,
            ops_quiesce,
            ops_release,
        };
    }

    syle_nested_status nested_engine::handle_virt_exit(uint32_t cpu_id, uint32_t exit_code, uint64_t, uint32_t,
                                                       uint64_t, uint64_t) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        switch (exit_code) {
            case SYLE_SVM_EXIT_STGI:
                _gif = true;
                guard.commit();
                return SYLE_NESTED_CONTINUE;
            case SYLE_SVM_EXIT_CLGI:
                _gif = false;
                guard.commit();
                return SYLE_NESTED_CONTINUE;
            case SYLE_SVM_EXIT_VMRUN:
            case SYLE_SVM_EXIT_VMLOAD:
            case SYLE_SVM_EXIT_VMSAVE:
            case SYLE_SVM_EXIT_INVLPGA:
            case SYLE_SVM_EXIT_SKINIT:
                /* VMCB12->VMCB02 execution hooks attach here once native SVM host entry is enabled. */
                guard.commit();
                return SYLE_NESTED_NOT_HANDLED;
            default:
                guard.commit();
                return SYLE_NESTED_NOT_HANDLED;
        }
    }

    syle_nested_status nested_engine::handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                      uint64_t &value) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        if (msr == SYLE_SVM_MSR_VM_CR) {
            if (!write) {
                value = _vm_cr;
                guard.commit();
                return SYLE_NESTED_CONTINUE;
            }
            if ((_vm_cr & kVmCrLockBit) && ((value ^ _vm_cr) & (kVmCrLockBit | kVmCrSvmDisBit)))
                return SYLE_NESTED_FAULT;
            _vm_cr = value & (kVmCrLockBit | kVmCrSvmDisBit | 0x7u);
            guard.commit();
            return SYLE_NESTED_CONTINUE;
        }
        if (msr == SYLE_SVM_MSR_VM_HSAVE_PA) {
            if (!write) {
                value = _hsave_pa;
                guard.commit();
                return SYLE_NESTED_CONTINUE;
            }
            if ((value & 0xfffu) || (value & ~_max_pa_mask))
                return SYLE_NESTED_FAULT;
            _hsave_pa = value;
            guard.commit();
            return SYLE_NESTED_CONTINUE;
        }
        guard.commit();
        return SYLE_NESTED_NOT_HANDLED;
    }

    syle_nested_status nested_engine::run_slice(uint32_t cpu_id, uint64_t, uint64_t &consumed) noexcept {
        if (!_ready || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        consumed = 0;
        guard.commit();
        return SYLE_NESTED_NOT_HANDLED;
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
