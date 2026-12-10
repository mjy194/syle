#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    struct syle_host_lane_access {
            void *context;
            bool (*read)(void *, uint32_t lane, uint32_t field, uint64_t *);
            bool (*write)(void *, uint32_t lane, uint32_t field, uint64_t);
    };

    bool syle_hv_read_lane(uint32_t, uint32_t, uint64_t *);
    bool syle_hv_write_lane(uint32_t, uint32_t, uint64_t);
#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>

namespace syle {

    using host_lane_id = uint32_t;

    /* Uniform physical execution channel over local BSP or remote AP mailbox.
     * read/write are required; lifecycle & cross-CPU SMP hooks are optional when
     * borrowing existing session/EPT owners. */
    struct host_lane_ops {
            void *ctx{};
            bool (*read)(void *ctx, host_lane_id lane, uint32_t field, uint64_t *out) noexcept {};
            bool (*write)(void *ctx, host_lane_id lane, uint32_t field, uint64_t value) noexcept {};
            bool (*bind_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*release_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*select_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa) noexcept {};
            bool (*invept)(void *ctx, host_lane_id lane, uint64_t eptp, bool global) noexcept {};
            bool (*kick)(void *ctx, host_lane_id lane) noexcept {};
            /* Cross-CPU SMP primitives (broadcast Stage-2 TLB flush, cache rendezvous, remote enter). */
            bool (*invalidate_stage2)(void *ctx, uint64_t lane_mask, uint64_t root_pointer, bool global) noexcept {};
            bool (*cache_rendezvous)(void *ctx, uint64_t lane_mask) noexcept {};
            bool (*enter_lane)(void *ctx, host_lane_id lane, void *run_ctx) noexcept {};
    };

}  // namespace syle
}
#endif /* __cplusplus */
