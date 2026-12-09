#ifndef SYLE_HV_SVM_NESTED_ENGINE_HPP
#define SYLE_HV_SVM_NESTED_ENGINE_HPP

#include <cstdint>

#include "../../support/atomic_tx_guard.hpp"
#include "../abi/nested_ops.h"
#include "vmcb.h"

namespace syle::svm {

    /* Freestanding C++20 AMD-V (SVM) nested virtualization engine.
     * Implements the exact same vendor-neutral syle_nested_ops contract as Intel VT-x:
     * manages VM_CR / VM_HSAVE_PA MSRs, GIF (STGI/CLGI), and L1/L2 VMCB12->VMCB02 dispatch. */
    class nested_engine final {
        public:
            nested_engine() noexcept = default;
            nested_engine(const nested_engine &) = delete;
            nested_engine &operator=(const nested_engine &) = delete;
            nested_engine(nested_engine &&) = delete;
            nested_engine &operator=(nested_engine &&) = delete;

            [[nodiscard]] bool init(uint64_t max_physical_bits = 48u) noexcept;
            [[nodiscard]] syle_nested_ops ops() noexcept;

            [[nodiscard]] syle_nested_status handle_virt_exit(uint32_t cpu_id, uint32_t exit_code, uint64_t rip,
                                                              uint32_t insn_len, uint64_t exit_info1,
                                                              uint64_t rflags) noexcept;
            [[nodiscard]] syle_nested_status handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                             uint64_t &value) noexcept;
            [[nodiscard]] syle_nested_status run_slice(uint32_t cpu_id, uint64_t budget, uint64_t &consumed) noexcept;
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool release() noexcept;

            [[nodiscard]] bool ready() const noexcept { return _ready; }
            [[nodiscard]] bool quiesced() const noexcept { return _quiesced; }
            [[nodiscard]] bool released() const noexcept { return _released; }
            [[nodiscard]] bool failed() const noexcept { return _tx.is_failed(); }
            [[nodiscard]] bool gif() const noexcept { return _gif; }
            [[nodiscard]] uint64_t vm_cr() const noexcept { return _vm_cr; }
            [[nodiscard]] uint64_t hsave_pa() const noexcept { return _hsave_pa; }

            [[nodiscard]] static bool is_msr_supported(uint32_t msr) noexcept;

        private:
            static constexpr uint64_t kVmCrLockBit = UINT64_C(1) << 3;
            static constexpr uint64_t kVmCrSvmDisBit = UINT64_C(1) << 4;

            detail::atomic_tx_state _tx{};
            uint64_t _max_pa_mask{};
            uint64_t _vm_cr{};
            uint64_t _hsave_pa{};
            bool _gif{true};
            bool _ready{};
            bool _quiesced{};
            bool _released{};
    };

}  // namespace syle::svm
#endif /* SYLE_HV_SVM_NESTED_ENGINE_HPP */
