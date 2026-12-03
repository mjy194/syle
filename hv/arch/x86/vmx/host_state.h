#ifndef SYLE_VMX_HOST_STATE_H
#define SYLE_VMX_HOST_STATE_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#include <stdint.h>
struct lvh_context;
struct lvh_ops;
struct vmx_cpu_resource;
struct vmx_vmcs_resource;
struct sg_memory_ops;
/* Initialize an exclusively owned, inactive VMX control page. Caller MUST
 * reject aliases with Guest memory, EPT and other control pages first. This
 * helper validates the hardware address limit, establishes WB, maps, zeros
 * and writes the revision; it never allocates or releases the page. basic
 * must come from validated IA32_VMX_BASIC, physical_bits from CPU discovery. */
bool vmx_region_initialize(uint64_t page, uint64_t basic, unsigned physical_bits,
                           const struct sg_memory_ops *);
/* Internal hardware transitions over already validated, initialized control
 * pages on the owning pinned CPU. No allocation, Guest loading or cleanup.
 * Enable failure retains an inactive CPU; select failure retains VMXON and
 * the VMCS page, possibly cleared but not current. Neither authorizes entry.
 * These are initial binding operations, not a detach/rebind or migration API. */
bool vmx_cpu_enable(struct vmx_cpu_resource *, const struct lvh_ops *);
bool vmx_vmcs_select(const struct vmx_cpu_resource *,
                     struct vmx_vmcs_resource *, const struct lvh_ops *);
/* Internal pinned-CPU operations shared by firmware and direct-kernel loaders.
 * owner must be validated and bound before use. Capture follows capability
 * discovery; return-state programming requires the intended VMCS current.
 * A failed write may leave a partial VMCS: callers retain ownership and must
 * not enter it until complete reprogramming or successful teardown. */
bool vmx_host_read_caps(struct lvh_context *);
bool vmx_host_capture(struct lvh_context *);
/* Program the prepared Guest field plan into the selected VMCS. This does
 * not capture/program host state or mark the execution context ready. */
bool vmx_vmcs_program_guest(struct lvh_context *);
bool vmx_host_program_return(struct lvh_context *, uint64_t rsp, uint64_t rip);
#ifdef __cplusplus
}
#endif
#endif
