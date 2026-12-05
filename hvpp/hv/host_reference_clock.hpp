#ifndef SYLE_HV_HOST_REFERENCE_CLOCK_HPP
#define SYLE_HV_HOST_REFERENCE_CLOCK_HPP

#include "host_reference_clock.h"

namespace syle::hv_runtime {

    uint32_t hv_ref_read(const firmware_reference_clock &clock, firmware_reference_sample &sample) noexcept;
    bool hv_ref_sequence_valid(const firmware_reference_clock &clock, uint32_t sequence) noexcept;
    bool hv_ref_start(firmware_reference_clock &clock, lhcr_source &source, uint64_t last,
                      const firmware_reference_clock_ops &ops,
                      bool (*read_ref_tsc_msr)(uint64_t *),
                      bool (*native_tsc_scale)(uint64_t *)) noexcept;
    bool hv_ref_stop(firmware_reference_clock &clock, lhcr_source &source,
                     const firmware_reference_clock_ops &ops) noexcept;

}  // namespace syle::hv_runtime

#endif /* SYLE_HV_HOST_REFERENCE_CLOCK_HPP */
