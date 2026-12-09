#ifndef SYLE_HV_VMX_NESTED_SHADOW_EPT_H
#define SYLE_HV_VMX_NESTED_SHADOW_EPT_H

#include <stdbool.h>
#include <stdint.h>

#include "nested_ept.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    struct vmx_nested_win_ept_state {
            uint64_t root_hpa;
            uint64_t eptp;
            unsigned pages;
    };

    struct vmx_nested_shadow_ept_io {
            void *ctx;
            uint64_t vmcs_page;
            uint64_t (*alloc_page)(void *ctx);
            bool (*is_forbidden_page)(void *ctx, uint64_t hpa, uint64_t vmcs_page);
            uint64_t *(*map_page)(void *ctx, uint64_t hpa);
            bool (*wb_page)(void *ctx, uint64_t hpa);
            bool (*release_page)(void *ctx, uint64_t hpa);
            bool (*flush_ept)(void *ctx, uint64_t eptp);
            bool (*ram_page)(void *ctx, uint64_t gpa, uint8_t access, uint64_t *hpa, const uint64_t **view,
                             uint8_t *perms);
            void (*fatal_abort)(void *ctx);
    };

    bool vmx_nested_win_ept_init(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    bool vmx_nested_win_ept_reset(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    void vmx_nested_win_ept_drop(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    bool vmx_nested_windows_wb_ram(const struct vmx_nested_shadow_ept_io *io, const struct nested_ept_result *r);
    bool vmx_nested_win_ept_fill_2m(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io,
                                    uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                    const struct nested_ept_result *r);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    [[nodiscard]] bool win_ept_init(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool win_ept_reset(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    void win_ept_drop(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool windows_wb_ram(const vmx_nested_shadow_ept_io &io, const nested_ept_result &r) noexcept;
    [[nodiscard]] bool win_ept_fill_2m(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io,
                                       uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                       const nested_ept_result &r) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_SHADOW_EPT_H */
