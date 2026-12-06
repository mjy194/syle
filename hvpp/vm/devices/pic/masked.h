#ifndef SYLE_DEVICE_PIC_MASKED_H
#define SYLE_DEVICE_PIC_MASKED_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct lpic_chip {
        uint8_t phase, vector, cascade;
        bool started, aeoi;
};

struct lpic_state {
        uint8_t master, slave;
        bool failed;
        struct lpic_chip chip[2];
};

bool lpic_access(struct lpic_state *, unsigned port, bool write, uint8_t *value, uint64_t rflags);
bool lpic_entry_ok(const struct lpic_state *, uint64_t rflags);
void lpic_init(struct lpic_state *);
#ifdef __cplusplus
}
#endif
#endif
