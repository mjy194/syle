#ifndef SYLE_HOST_POINTER_H
#define SYLE_HOST_POINTER_H
#include <stdbool.h>
#include <stdint.h>
/* Relative host input: button bits 0/1/2 are left/right/middle; positive
 * X points right, positive Y down. Serialized coordinator calls in the host
 * address space. Read consumes one sample, does not wait, and leaves output
 * unchanged when unavailable. Availability can change between calls.
 * This does not configure physical interrupts or grant Guest device access. */
#ifdef __cplusplus
extern "C" {
#endif
#ifndef SYLE_HOST_POINTER_SAMPLE_DEFINED
#define SYLE_HOST_POINTER_SAMPLE_DEFINED
struct host_pointer_sample { uint8_t buttons; int8_t dx,dy; };
#endif
bool host_pointer_present(void);
bool host_pointer_read(struct host_pointer_sample *);
#ifdef __cplusplus
}
#endif
#endif
