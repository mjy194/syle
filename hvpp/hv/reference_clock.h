#ifndef SYLE_FIRMWARE_REFERENCE_CLOCK_H
#define SYLE_FIRMWARE_REFERENCE_CLOCK_H
#ifdef __cplusplus
    extern "C" {
#endif

    #include "../../hv/linux_host_clock_runtime.h"

    struct firmware_reference_clock;

    struct firmware_reference_sample {
            uint64_t ticks, tsc, scale;
    };

    typedef uint32_t (*firmware_reference_read)(const struct firmware_reference_clock *,
                                                struct firmware_reference_sample *);

    struct firmware_reference_clock_ops {
            uint64_t (*allocate)(void);
            void *(*map)(uint64_t);
            bool (*write)(uint64_t);
            bool (*release)(uint64_t);
            firmware_reference_read read;
    };

    /* Host-owned reference page and its fallback binding; serialized BSP sampling.
     * Retain storage until the outer hypervisor is detached and the page freed. */
    struct m2_hv_tsc_page {
            uint32_t sequence, reserved;
            uint64_t scale, offset;
    };

    struct firmware_reference_clock {
            struct lhcr_source fallback;
            firmware_reference_read read;
            const struct m2_hv_tsc_page *view;
            uint64_t page, last, fast_reads;
            uint32_t verified_sequence;
            bool attached, closing;
            uint64_t vmx_multiplier, vmx_offset;
    };

    /* Stable object/ops and serialized caller required until stop succeeds.
     * False may retain hardware resources: retry stop, never reset the object. */
    /* Samples must match the fallback CPU/epoch and never move backwards.
     * Failure preserves the output and last published reference; sequence
     * verification may be invalidated. */
    bool frc_sample(void *, struct lhc_sample *);
    bool frc_page_start(struct firmware_reference_clock *, struct lhcr_source *, uint64_t,
                        const struct firmware_reference_clock_ops *);
    bool frc_stop(struct firmware_reference_clock *, struct lhcr_source *, const struct firmware_reference_clock_ops *);
#ifdef __cplusplus
    }
#endif

#endif
