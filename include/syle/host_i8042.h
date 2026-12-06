#ifndef SYLE_HOST_I8042_H
#define SYLE_HOST_I8042_H
#include <stdint.h>
#include <stdbool.h>
/* Trusted, serialized access to the host's legacy controller. Data reads
 * consume input. Command/data pairs must not interleave with another user.
 * No arbitrary port access; no Guest values may bypass virtual command policy.
 * Writes wait for a bounded number of status samples. False means no byte was
 * emitted by that call; earlier command bytes may already have been emitted.
 * True confirms port output only, not a device response. Do not replay a
 * partially emitted command/data sequence after failure. */
#ifdef __cplusplus
extern "C" {
#endif
uint8_t host_i8042_status(void);
uint8_t host_i8042_read_data(void);
bool host_i8042_write_command(uint8_t);
bool host_i8042_write_data(uint8_t);
#ifdef __cplusplus
}
#endif
#endif
