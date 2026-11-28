#ifndef STAGE0_EXCEPTIONS_H
#define STAGE0_EXCEPTIONS_H
#include <efi.h>
struct frame {
    UINT64 r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax;
    UINT64 vector,error,rip,cs,rflags,rsp,ss;
};
void exceptions_init(void);
void exceptions_set_irq(unsigned vector, void (*handler)(void));
/* 0: mirrored output, 1: UART only, 2: framebuffer only. */
void log_output_mode(unsigned mode);
__attribute__((noreturn)) void panic(const char *message);
void log_text(const char *s);
void log_hex(UINT64 value);
#endif
