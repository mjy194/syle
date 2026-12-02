#include "../../include/syle/host_smp_boot.h"
#include <assert.h>
#include <stdio.h>

static unsigned online, calls, fail_at, wait_calls, online_after;
static uint32_t fault;
static bool fault_after;
static struct host_apic apic = {.x2apic = true};
/* Exact original wire sequence, including the 8254 delay units. */
static const unsigned sequence[] = {0xc500, 11932, 0x8500, 239, 0x608, 239, 0x608};
bool host_apic_send(const struct host_apic *a, uint32_t target, uint32_t command) {
    assert(a == &apic && target == 42);
    assert(calls < 7 && !(calls & 1) && command == sequence[calls]);
    calls++;
    return calls != fail_at;
}
bool host_smp_boot_delay(unsigned ticks) {
    if (calls < 7) {
        assert((calls & 1) && ticks == sequence[calls]);
    } else {
        assert(ticks == 1193);
        wait_calls++;
        if (fault_after) __atomic_store_n(&fault, 1, __ATOMIC_RELEASE);
        if (online_after && wait_calls == online_after)
            __atomic_store_n(&online, 1, __ATOMIC_RELEASE);
    }
    calls++;
    return calls != fail_at;
}
static void reset(void) {
    online = fault = calls = fail_at = wait_calls = online_after = 0;
    fault_after = false;
}
static enum host_ap_start_result start(void) {
    return host_smp_start_ap(&apic, 42, 0x8000, &online, &fault);
}
int main(void) {
    for (unsigned i = 1; i <= 7; i++) {
        reset(); fail_at = i;
        assert(start() == HOST_AP_START_SEND && calls == i && !wait_calls);
    }
    reset(); fail_at = 8;
    assert(start() == HOST_AP_START_WAIT && wait_calls == 1);
    reset(); fault_after = true;
    assert(start() == HOST_AP_START_WAIT && wait_calls == 1);
    reset();
    assert(start() == HOST_AP_START_WAIT && wait_calls == 2000);
    reset(); online_after = 1;
    assert(start() == HOST_AP_STARTED && wait_calls == 1);
    reset(); online_after = 2000;
    assert(start() == HOST_AP_STARTED && wait_calls == 2000);
    reset(); online = 1;
    assert(start() == HOST_AP_START_INVALID && !calls);
    reset(); fault = 1;
    assert(start() == HOST_AP_START_INVALID && !calls);
    reset();
    const uint64_t invalid[] = {0, 0x8001, 0x100000, UINT64_MAX};
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); i++)
        assert(host_smp_start_ap(&apic, 42, invalid[i], &online, &fault) == HOST_AP_START_INVALID);
    assert(host_smp_start_ap(NULL, 42, 0x8000, &online, &fault) == HOST_AP_START_INVALID);
    assert(host_smp_start_ap(&apic, 42, 0x8000, NULL, &fault) == HOST_AP_START_INVALID);
    assert(host_smp_start_ap(&apic, 42, 0x8000, &online, NULL) == HOST_AP_START_INVALID);
    apic.x2apic = false;
    assert(start() == HOST_AP_START_INVALID);
    uint32_t registers[1024] = {0};
    apic.registers = registers;
    assert(host_smp_start_ap(&apic, 256, 0x8000, &online, &fault) == HOST_AP_START_INVALID);
    assert(!calls);
    online_after = 1;
    assert(start() == HOST_AP_STARTED);
    puts("host AP startup sequence PASS");
}
