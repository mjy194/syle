#include "../core/firmware_host_pool.h"
#include "../../hvpp/hv/host/host_pool.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    struct firmware_host_pool *p = syle_hv_host_pool_checked(sizeof(*p), _Alignof(struct firmware_host_pool),
                                                            SYLE_HOST_POOL_LAYOUT);
    assert(p == syle_hv_host_pool());
    assert((uintptr_t)p % _Alignof(struct firmware_host_pool) == 0);
    assert(!p->resources.resources_started && !p->resources.resources_ready);
#ifdef SYLE_HOST_PARALLEL
    assert(!p->count && !p->aps[0].request);
#endif

    p->bsp.control = (struct firmware_cpu_control){.cr0 = 1, .cr3 = 2, .cr4 = 4};
    assert(syle_hv_host_pool_control_intact(false, 1, 2, 4));
    assert(!syle_hv_host_pool_control_intact(true, 1, 2, 4));
    assert(!syle_hv_host_pool_control_intact(false, 9, 2, 4));
    assert(!syle_hv_host_pool_control_intact(false, 1, 9, 4));
    p->bsp.control.vmxe_changed = true;
    assert(!syle_hv_host_pool_control_intact(false, 1, 2, 4));
    assert(syle_hv_host_pool_control_intact(false, 1, 2, 0x2004));

    uint64_t out = 23;
    assert(!syle_hv_host_pool_planned_field(0x4000, &out) && out == 23);
    p->bsp.host.plan.count = 2;
    p->bsp.host.plan.fields[0].encoding = 0x4000;
    p->bsp.host.plan.fields[0].value = 51;
    p->bsp.host.plan.fields[1].encoding = 0x4002;
    p->bsp.host.plan.fields[1].value = 52;
    assert(syle_hv_host_pool_planned_field(0x4002, &out) && out == 52);
    assert(!syle_hv_host_pool_planned_field(0x4012, &out) && out == 52);
    assert(!syle_hv_host_pool_planned_field(0x4000, NULL));
    p->bsp.host.plan.count = LVP_MAX_FIELDS + 1;
    assert(!syle_hv_host_pool_planned_field(0x4000, &out) && out == 52);
    puts("host pool: aligned shared storage, BSP state guard, bounded field lookup PASS");
}
