#ifndef SYLE_HV_VMX_NESTED_ENGINE_H
#define SYLE_HV_VMX_NESTED_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../abi/nested_ops.h"
#include "nested_vmx.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

#define SYLE_VMX_CLEARED_VMCS12_TAG UINT64_C(0x53594c45434c5201)
#define SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT 4u

    /* Pure capability configuration for synthesizing virtual Intel VMX MSRs (0x480..0x492). */
    struct vmx_nested_caps_config {
            bool windows_profile;
            bool pmu_available;
            bool secondary_tsc_scaling;
            bool vmx_timer_enabled;
            uint32_t timer_shift;
            uint64_t extra_cr4;
    };

    /* Host hooks supplied by the owning runtime/backend to execute nested operations. */
    struct vmx_nested_host_hooks {
            void *ctx;
            enum syle_nested_status (*handle_insn)(void *ctx, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                   uint32_t insn_len, uint64_t qualification, uint64_t rflags);
            enum syle_nested_status (*handle_msr)(void *ctx, uint32_t cpu_id, uint32_t msr, bool write,
                                                  uint64_t *value);
            enum syle_nested_status (*enter_l2_slice)(void *ctx, uint32_t cpu_id, uint64_t budget, uint64_t *consumed);
            bool (*quiesce)(void *ctx);
            bool (*release)(void *ctx);
    };

    /* Fail-closed VMX nested engine wrapper implementing syle_nested_ops. */
    struct vmx_nested_engine {
            struct vmx_nested_host_hooks hooks;
            bool bound;
            bool quiesced;
            bool released;
            bool failed;
    };

    /* Pure VMX nested MSR helpers (zero host-global dependency). */
    bool vmx_nested_msr_supported(uint32_t msr);
    bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value);

    /* Pure VMCS12 cleared-region persistence and parking helpers. */
    struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page);
    bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                        bool (*read_ram)(void *, uint64_t, void *, size_t));
    bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                        bool (*write_ram)(void *, uint64_t, const void *, size_t));

    /* Bind a VMX nested engine instance and export its vendor-neutral syle_nested_ops table. */
    bool vmx_nested_engine_bind(struct vmx_nested_engine *engine, const struct vmx_nested_host_hooks *hooks,
                                struct syle_nested_ops *out_ops);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>

#include "../../../support/atomic_tx_guard.hpp"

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
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_ENGINE_H */
