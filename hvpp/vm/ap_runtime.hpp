#ifndef SYLE_VM_AP_RUNTIME_HPP
#define SYLE_VM_AP_RUNTIME_HPP

#include "ap_runtime.h"

namespace syle::vm_runtime {

bool ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t &imcr_index, uint8_t &imcr,
                void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value)) noexcept;

void ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                     fcp_result &r) noexcept;

bool ap_clock_read_exit(uint64_t reason, void *ctx,
                        bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;

bool ap_nested_register_exit(uint64_t reason, void *ctx,
                             bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;

bool ap_bsp_lapic_mmio(const fmm_memory &m, const fat_exit &e,
                       const syle_ap_bsp_lapic_mmio_ops &ops) noexcept;

bool ap_bsp_icr_mmio(const fmm_memory &m, const fat_exit &e,
                     const syle_ap_bsp_icr_mmio_ops &ops) noexcept;

bool ap_publish_lane_run(unsigned id, const syle_ap_publish_lane_ops &ops) noexcept;

bool ap_prepare_entry_run(unsigned &vector, const syle_ap_prepare_entry_ops &ops) noexcept;
bool ap_cpuid_query(uint32_t leaf, uint32_t sub, cpu_cpuid_result &out,
                    const syle_ap_cpuid_ops &ops) noexcept;
cpu_msr_model_result ap_msr_model_access(uint32_t msr, bool write, uint64_t &operand,
                                         const syle_ap_msr_model_ops &ops) noexcept;

}  // namespace syle::vm_runtime

#endif /* SYLE_VM_AP_RUNTIME_HPP */
