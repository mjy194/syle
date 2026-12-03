#pragma once
#include "../../../hv/firmware_fwcfg.h"
#include "../../../hv/ramfb_config.h"

/* Guest-visible fw_cfg stream and RAM framebuffer state. The platform revokes
 * display consumers before the owning VM destroys this bank. */
struct frfb_state {
        struct ramfb_config config;
        uint64_t transfers, configurations;
        uint32_t address_high;
        bool active;
};

struct fwc_state {
        struct ffc_state stream;
        struct frfb_state graphics;
        bool failed;
        unsigned stage;
};
