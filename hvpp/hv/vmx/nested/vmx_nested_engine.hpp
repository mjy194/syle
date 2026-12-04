#ifndef SYLE_HV_VMX_NESTED_ENGINE_HPP
#define SYLE_HV_VMX_NESTED_ENGINE_HPP

#include <cstddef>
#include <cstdint>

#include "../../../support/atomic_tx_guard.hpp"
#include "vmx_nested_engine.h"

namespace syle::vmx {

    /* Freestanding C++20 Intel VT-x nested virtualization engine.
     * Encapsulates VMX capability MSR synthesis, VMCS12 cleared-region persistence,
     * fail-closed transaction guarding, and vendor-neutral syle_nested_ops export. */
    class nested_engine final {
        public:
            nested_engine() noexcept = default;
            nested_engine(const nested_engine &) = delete;
            nested_engine &operator=(const nested_engine &) = delete;
            nested_engine(nested_engine &&) = delete;
            nested_engine &operator=(nested_engine &&) = delete;

            [[nodiscard]] bool bind(const vmx_nested_host_hooks &hooks) noexcept;
            [[nodiscard]] syle_nested_ops ops() noexcept;

            [[nodiscard]] syle_nested_status handle_virt_exit(uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                              uint32_t insn_len, uint64_t qualification,
                                                              uint64_t rflags) noexcept;
            [[nodiscard]] syle_nested_status handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                             uint64_t &value) noexcept;
            [[nodiscard]] syle_nested_status run_slice(uint32_t cpu_id, uint64_t budget, uint64_t &consumed) noexcept;
            [[nodiscard]] bool quiesce() noexcept;
            [[nodiscard]] bool release() noexcept;

            [[nodiscard]] bool bound() const noexcept { return _bound; }
            [[nodiscard]] bool quiesced() const noexcept { return _quiesced; }
            [[nodiscard]] bool released() const noexcept { return _released; }
            [[nodiscard]] bool failed() const noexcept { return _tx.is_failed(); }

            [[nodiscard]] static bool is_msr_supported(uint32_t msr) noexcept;
            [[nodiscard]] static bool read_capability_msr(uint32_t msr, const vmx_nested_caps_config &cfg,
                                                          uint64_t &value) noexcept;
            [[nodiscard]] static nvmx *find_parked(nvmx *parked, unsigned count, uint64_t page) noexcept;
            [[nodiscard]] static bool bind_cleared_region(nvmx &vmcs, uint64_t page, bool clear, void *ram_ctx,
                                                          bool (*read_ram)(void *, uint64_t, void *, size_t)) noexcept;
            [[nodiscard]] static bool save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS],
                                                          void *ram_ctx,
                                                          bool (*write_ram)(void *, uint64_t, const void *,
                                                                            size_t)) noexcept;

        private:
            vmx_nested_host_hooks _hooks{};
            detail::atomic_tx_state _tx{};
            bool _bound{};
            bool _quiesced{};
            bool _released{};
    };

}  // namespace syle::vmx
#endif /* SYLE_HV_VMX_NESTED_ENGINE_HPP */
