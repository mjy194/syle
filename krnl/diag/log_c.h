#ifndef SYLE_KRNL_DIAG_LOG_C_H
#define SYLE_KRNL_DIAG_LOG_C_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void log_text(const char *s);
void log_hex(uint64_t value);
void log_output_mode(unsigned mode);
bool host_log_checkpoint(void);
bool host_log_failure_checkpoint(void);
__attribute__((noreturn)) void panic(const char *message);

#ifdef __cplusplus
}
#endif

#endif /* SYLE_KRNL_DIAG_LOG_C_H */
