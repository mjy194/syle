#ifndef SYLE_HV_HOST_POOL_H
#define SYLE_HV_HOST_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

struct firmware_host_pool;

/* Instance-lifetime storage; views must match the compiled layout. */
struct firmware_host_pool *syle_hv_host_pool(void);
struct firmware_host_pool *syle_hv_host_pool_checked(size_t bytes, size_t alignment, unsigned profile)
    __attribute__((const));
bool syle_hv_host_pool_control_intact(bool host_dirty, uint64_t cr0, uint64_t cr3, uint64_t cr4);
/* Test the current execution owner's VMCS, not merely a retained VMX session. */
bool syle_hv_host_pool_vmcs_selected(const struct firmware_host_pool *, unsigned guest_cpus);
unsigned syle_hv_host_pool_owner(unsigned guest_cpu, unsigned host_count);
unsigned syle_hv_selected_vcpu(void);
uint32_t syle_hv_selected_lane(void);
uint8_t syle_hv_timer_shift(void);
void syle_hv_cr0_fixed(uint64_t *fixed0, uint64_t *fixed1);
void syle_hv_cr4_fixed(uint64_t *fixed0, uint64_t *fixed1);
bool syle_hv_tsc_uncertain_ok(unsigned owner, uint64_t limit);
/* On failure, leave the caller's output unchanged. */
bool syle_hv_host_pool_planned_field(uint32_t encoding, uint64_t *out);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle {
    constexpr unsigned lane_owner(unsigned vcpu, unsigned lanes) noexcept { return vcpu % lanes; }
    firmware_host_pool &host_pool() noexcept;
    bool host_pool_control_intact(bool host_dirty, uint64_t cr0, uint64_t cr3, uint64_t cr4) noexcept;
    bool host_pool_planned_field(uint32_t encoding, uint64_t &out) noexcept;
    unsigned selected_vcpu() noexcept;
    uint32_t selected_lane() noexcept;
    uint8_t timer_shift() noexcept;
    void cr0_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept;
    void cr4_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept;
    bool tsc_uncertain_ok(unsigned owner, uint64_t limit) noexcept;
}
}
#endif /* __cplusplus */

#endif
