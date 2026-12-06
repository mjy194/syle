#ifndef SYLE_DEVICES_PIC_MASTER_H
#define SYLE_DEVICES_PIC_MASTER_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct pm04_ticket {
        uint64_t domain, serial, generation;
        uint8_t source, vector;
};

struct pic_master_04 {
        uint64_t seen3;
        uint8_t sources;
        uint64_t domain, seen0, seen4, seen5, serial;
        struct pm04_ticket reserved, completed;
        uint8_t imr, vector, phase, irr, isr;
        bool level4, level5, initialized, aeoi, read_isr, mask_pending, quarantined;
};

/* New domain only after complete guest teardown. No pointers/callbacks; caller
 * stages full domain. Source updates never mean guest interrupt delivery. */
/* Fixed supported lines: IRQ0/4, optionally IRQ3/5. Configuration is immutable
 * for this domain; hardware ICW reinitialization preserves it. */
bool pm04_init_sources(struct pic_master_04 *, uint64_t domain, uint64_t edges0, bool level4, uint8_t sources);
bool pm04_init(struct pic_master_04 *, uint64_t domain, uint64_t edges0, bool level4);
bool pm04_edges0(struct pic_master_04 *, uint64_t domain, uint64_t cumulative);
bool pm04_pulse3(struct pic_master_04 *, uint64_t domain);
bool pm04_level4(struct pic_master_04 *, uint64_t domain, bool level);
/* Optional sources are admitted by the instance configuration. */
bool pm04_level5(struct pic_master_04 *, uint64_t, bool);
bool pm04_access(struct pic_master_04 *, uint16_t port, bool write, uint8_t *, bool slave_all_masked);
bool pm04_peek(const struct pic_master_04 *, uint8_t *source, uint8_t *vector);
bool pm04_reserve(struct pic_master_04 *, struct pm04_ticket *);
bool pm04_accept(struct pic_master_04 *, const struct pm04_ticket *);
bool pm04_cancel(struct pic_master_04 *, const struct pm04_ticket *);
bool pm04_quarantine(struct pic_master_04 *, const struct pm04_ticket *);
#ifdef __cplusplus
}
#endif
#endif
