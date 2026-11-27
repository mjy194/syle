#ifndef SYLE_KERNEL_DEBUGGER_H
#define SYLE_KERNEL_DEBUGGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct frame;
void kernel_debug_stop(const char *reason, void (*inspect)(void));
bool kernel_debug_trap(const struct frame *f);
void kernel_debug_fault(const struct frame *f, unsigned long long cr2);
void kernel_debug_register_stacks(const void *kernel, size_t kernel_size,
                                  const void *syscall, size_t syscall_size);
unsigned kernel_debug_serial_begin(void);
bool kernel_debug_read_guest_entry(uint64_t gpa, uint64_t *entry);
#ifdef SYLE_M2_WINDOWS
bool kernel_debug_pf_armed(void);
void kernel_debug_pf_hit(void);
#endif
#ifdef SYLE_KERNEL_DEBUG_NESTED
bool kernel_debug_take_nested_break(unsigned reason);
bool kernel_debug_trace_cr0(void);
#endif
#endif
