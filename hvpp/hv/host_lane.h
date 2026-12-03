#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    struct syle_host_lane_access {
            void *context;
            bool (*read)(void *, uint32_t lane, uint32_t field, uint64_t *);
            bool (*write)(void *, uint32_t lane, uint32_t field, uint64_t);
    };

    bool syle_hv_bind_lane_access(uint32_t, const struct syle_host_lane_access *);
    bool syle_hv_read_lane(uint32_t, uint32_t, uint64_t *);
    bool syle_hv_write_lane(uint32_t, uint32_t, uint64_t);
#ifdef __cplusplus
    }
#endif
