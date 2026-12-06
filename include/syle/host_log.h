#ifndef SYLE_HOST_LOG_H
#define SYLE_HOST_LOG_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif


/* Kernel-owned diagnostic sinks. Normal logging and output-mode changes use
 * shared state: callers must serialize them. These synchronous calls do not
 * provide delivery acknowledgement or a general NMI-safe logging contract.
 * Strings must remain readable for the duration of the call. */
void log_text(const char *s);
void log_hex(uint64_t value);
/* 0: mirrored output, 1: UART only, 2: framebuffer only. */
void log_output_mode(unsigned mode);
/* M2 persistent-log sink. Serialized calls in the host address space, with
 * Guest execution stopped. Normal checkpoint must run while storage is idle
 * or from its active cooperative task; it cannot replace a suspended task.
 * Failure checkpoint runs on the coordinator (never inside that task), first
 * tries to drain it within a bounded budget, then persists the log. Draining
 * may execute retained callbacks, whose VM/queue/memory must remain valid.
 * False means unavailable or unsuccessful; callers may choose a fallback.
 * Neither operation flushes the Guest write window or releases its resources. */
bool host_log_checkpoint(void);
bool host_log_failure_checkpoint(void);
/* Stops the calling CPU; does not release caller-owned resources. */
__attribute__((noreturn)) void panic(const char *message);
#ifdef __cplusplus
}
#endif
#endif
