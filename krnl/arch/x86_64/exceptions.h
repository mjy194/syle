#ifndef SYLE_X86_64_EXCEPTIONS_H
#define SYLE_X86_64_EXCEPTIONS_H
#include <stdint.h>
#include "../../../include/syle/host_log.h"
#include "../../../include/syle/host_interrupt.h"
#ifdef __cplusplus
extern "C" {
#endif
struct frame {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax;
    uint64_t vector,error,rip,cs,rflags,rsp,ss;
};
void exceptions_init(void);
void exceptions_user_setup(uint64_t stack_top, void (*entry)(void));
#ifdef __cplusplus
}
#endif
#endif
