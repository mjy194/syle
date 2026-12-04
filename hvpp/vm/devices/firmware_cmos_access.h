#ifndef SYLE_FIRMWARE_CMOS_ACCESS_H
#define SYLE_FIRMWARE_CMOS_ACCESS_H
#include "../../../hv/firmware_cmos.h"
#include "../../../hv/firmware_apic_transaction.h"
#include "../../../hv/linux_external_irq.h"

enum fcr_access_kind {
    FCR_READ_INDEX,
    FCR_READ_ALARM,
    FCR_WRITE_RATE,
    FCR_WRITE_VALID
};
struct fcr_access_guard { bool busy, failed; };
/* Fixed RTC profile accesses. The caller owns stable instruction bytes and
 * exclusive RTC state. Commit RF/RIP before publishing an input result.
 * Callback failure or reentry poisons the guard and RTC; never retry it.
 * These accesses preserve time, interrupt state and all RTC registers. */
enum fat_result fcr_access(enum fcr_access_kind, struct fcr_access_guard *,
    struct fcr_state *, uint64_t registers[15], const struct fat_exit *,
    unsigned length, unsigned cpl, const uint8_t *bytes, size_t available,
    bool exclusive, void *context, lei_write write);
#endif
