#ifndef SYLE_HOST_DEBUG_H
#define SYLE_HOST_DEBUG_H
#include <stdbool.h>
#include <stdint.h>
/* Synchronous serialized stop on the management CPU. The caller keeps its
 * execution context and Guest memory stable until return. inspect and read
 * are borrowed only for this stop; NULL read disables Guest table inspection.
 * No reentrant stops or concurrent Guest execution are supported. */
void host_debug_stop(const char *reason,void (*inspect)(void),
                     bool (*read)(uint64_t,uint64_t *));
#ifdef SYLE_WINDOWS_GUEST
bool host_debug_pf_armed(void);
void host_debug_pf_hit(void);
#endif
#ifdef SYLE_KERNEL_DEBUG_NESTED
bool host_debug_take_nested_break(unsigned reason);
bool host_debug_trace_cr0(void);
#endif
#endif
