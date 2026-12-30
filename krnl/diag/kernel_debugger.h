#ifndef SYLE_KERNEL_DEBUGGER_H
#define SYLE_KERNEL_DEBUGGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct frame;
void kernel_debug_stop(const char *reason, void (*inspect)(void));
void kernel_debug_stop_ctx(const char *reason, void (*inspect)(void),
                           bool (*read)(uint64_t, uint64_t *));
void kernel_debug_set_cmd_handler(bool (*handler)(const char *cmd));
bool host_debug_pf_armed(void);
void host_debug_pf_hit(void);
bool kernel_debug_trap(const struct frame *f);
void kernel_debug_fault(const struct frame *f, unsigned long long cr2);
void kernel_debug_register_stacks(const void *kernel, size_t kernel_size,
                                  const void *syscall, size_t syscall_size);
unsigned krnl_diag_serial_begin(void);
#ifdef __cplusplus
}
#endif
#endif
