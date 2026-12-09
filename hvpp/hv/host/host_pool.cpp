#include "host_pool.h"

#include "../../../hv/core/firmware_host_pool.h"

namespace {
    constinit firmware_host_pool g_host_pool{};
}

firmware_host_pool &syle::host_pool() noexcept {
    return g_host_pool;
}

bool syle::host_pool_control_intact(bool host_dirty, uint64_t cr0, uint64_t cr3, uint64_t cr4) noexcept {
    const auto &control = host_pool().bsp.control;
    constexpr uint64_t vmxe = 1u << 13;
    return !host_dirty && cr0 == control.cr0 && cr3 == control.cr3 &&
           cr4 == (control.cr4 | (control.vmxe_changed ? vmxe : 0));
}

bool syle::host_pool_planned_field(uint32_t encoding, uint64_t &out) noexcept {
    const auto &plan = host_pool().bsp.host.plan;
    if (plan.count > sizeof(plan.fields) / sizeof(plan.fields[0]))
        return false;
    for (unsigned i = 0; i < plan.count; ++i) {
        if (plan.fields[i].encoding == encoding) {
            out = plan.fields[i].value;
            return true;
        }
    }
    return false;
}

firmware_host_pool *syle_hv_host_pool(void) {
    return &syle::host_pool();
}

firmware_host_pool *syle_hv_host_pool_checked(size_t bytes, size_t alignment, unsigned profile) {
    if (bytes != sizeof(firmware_host_pool) || alignment != alignof(firmware_host_pool) ||
        profile != SYLE_HOST_POOL_LAYOUT)
        __builtin_trap();
    return syle_hv_host_pool();
}

bool syle_hv_host_pool_control_intact(bool host_dirty, uint64_t cr0, uint64_t cr3, uint64_t cr4) {
    return syle::host_pool_control_intact(host_dirty, cr0, cr3, cr4);
}

unsigned syle::selected_vcpu() noexcept {
#ifdef SYLE_HOST_PARALLEL
    return host_pool().selected;
#else
    return 0;
#endif
}

uint32_t syle::selected_lane() noexcept {
#ifdef SYLE_HOST_PARALLEL
    const auto &pool = host_pool();
    if (!pool.count)
        return 0;
    return syle::lane_owner(pool.selected, pool.count);
#else
    return 0;
#endif
}

unsigned syle_hv_host_pool_owner(unsigned guest_cpu, unsigned host_count) {
    return syle::lane_owner(guest_cpu, host_count);
}

uint8_t syle::timer_shift() noexcept {
    return host_pool().bsp.host.caps.timer_shift;
}

void syle::cr0_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept {
    const auto &caps = host_pool().bsp.host.caps;
    fixed0 = caps.cr0_fixed0;
    fixed1 = caps.cr0_fixed1;
}

void syle::cr4_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept {
    const auto &caps = host_pool().bsp.host.caps;
    fixed0 = caps.cr4_fixed0;
    fixed1 = caps.cr4_fixed1;
}

bool syle::tsc_uncertain_ok(unsigned owner, uint64_t limit) noexcept {
#ifdef SYLE_HOST_PARALLEL
    const auto &pool = host_pool();
    if (!owner)
        return true;
    if (owner > sizeof(pool.aps) / sizeof(pool.aps[0]))
        return false;
    return pool.aps[owner - 1].tsc_uncertainty <= limit;
#else
    (void)owner;
    (void)limit;
    return true;
#endif
}

unsigned syle_hv_selected_vcpu(void) {
    return syle::selected_vcpu();
}

uint32_t syle_hv_selected_lane(void) {
    return syle::selected_lane();
}

uint8_t syle_hv_timer_shift(void) {
    return syle::timer_shift();
}

void syle_hv_cr0_fixed(uint64_t *fixed0, uint64_t *fixed1) {
    uint64_t f0 = 0, f1 = 0;
    syle::cr0_fixed(f0, f1);
    if (fixed0)
        *fixed0 = f0;
    if (fixed1)
        *fixed1 = f1;
}

void syle_hv_cr4_fixed(uint64_t *fixed0, uint64_t *fixed1) {
    uint64_t f0 = 0, f1 = 0;
    syle::cr4_fixed(f0, f1);
    if (fixed0)
        *fixed0 = f0;
    if (fixed1)
        *fixed1 = f1;
}

bool syle_hv_tsc_uncertain_ok(unsigned owner, uint64_t limit) {
    return syle::tsc_uncertain_ok(owner, limit);
}

bool syle_hv_host_pool_vmcs_selected(const firmware_host_pool *pool, unsigned guest_cpus) {
    if (!pool)
        return false;
    const auto *session = &pool->bsp;
#ifdef SYLE_HOST_PARALLEL
    if (!pool->count || pool->count > sizeof(pool->aps) / sizeof(pool->aps[0]) + 1 ||
        pool->selected >= guest_cpus)
        return false;
    const unsigned owner = syle_hv_host_pool_owner(pool->selected, pool->count);
    if (owner)
        session = &pool->aps[owner - 1].session;
#else
    (void)guest_cpus;
#endif
    return session->host.cpu.active && session->backend.bound && session->backend.active && session->backend.current;
}

bool syle_hv_host_pool_planned_field(uint32_t encoding, uint64_t *out) {
    return out && syle::host_pool_planned_field(encoding, *out);
}
