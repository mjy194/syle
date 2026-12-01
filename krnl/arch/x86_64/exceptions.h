#ifndef SYLE_X86_64_EXCEPTIONS_H
#define SYLE_X86_64_EXCEPTIONS_H
#include <stdint.h>
struct frame {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax;
    uint64_t vector,error,rip,cs,rflags,rsp,ss;
};
void exceptions_init(void);
void exceptions_user_setup(uint64_t stack_top, void (*entry)(void));
void exceptions_set_irq(unsigned vector, void (*handler)(void));
/* 0: mirrored output, 1: UART only, 2: framebuffer only. */
void log_output_mode(unsigned mode);
__attribute__((noreturn)) void panic(const char *message);
void log_text(const char *s);
void log_hex(uint64_t value);
#endif
