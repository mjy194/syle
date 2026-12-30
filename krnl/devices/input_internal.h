#ifndef SYLE_KRNL_DEVICES_INPUT_INTERNAL_H
#define SYLE_KRNL_DEVICES_INPUT_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SYLE_HOST_POINTER_SAMPLE_DEFINED
#define SYLE_HOST_POINTER_SAMPLE_DEFINED
struct host_pointer_sample {
    uint8_t buttons;
    int8_t dx, dy;
};
#endif

uint8_t host_i8042_status(void);
uint8_t host_i8042_read_data(void);
bool host_i8042_write_command(uint8_t);
bool host_i8042_write_data(uint8_t);

bool host_pointer_present(void);
bool host_pointer_read(struct host_pointer_sample *);

#ifdef __cplusplus
}
#endif

#endif /* SYLE_KRNL_DEVICES_INPUT_INTERNAL_H */
