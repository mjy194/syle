#ifndef SYLE_X86_64_EXCEPTIONS_H
#define SYLE_X86_64_EXCEPTIONS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct frame {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax;
    uint64_t vector,error,rip,cs,rflags,rsp,ss;
};
void log_text(const char *s);
void log_hex(uint64_t value);
void log_output_mode(unsigned mode);
__attribute__((noreturn)) void panic(const char *message);
void exceptions_init(void);
void exceptions_set_irq(unsigned vector, void (*handler)(void));
void exceptions_user_setup(uint64_t stack_top, void (*entry)(void));
#ifdef __cplusplus
}
#endif
#endif
