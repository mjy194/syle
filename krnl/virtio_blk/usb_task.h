#ifndef SYLE_USB_TASK_H
#define SYLE_USB_TASK_H
/* One cooperative task on the coordinator CPU. The kernel uses the SysV
 * integer ABI and -mgeneral-regs-only. No guest-memory callback suspends. */
#include <stdbool.h>
#include <stdint.h>
static uintptr_t usb_caller_sp,usb_task_sp;
static _Alignas(16) uintptr_t usb_stack[8192];
static void (*usb_work)(void*);
static void *usb_work_context;
static bool usb_running;

static __attribute__((naked,noinline)) void usb_switch(
 uintptr_t *save __attribute__((unused)),uintptr_t load __attribute__((unused))){
 __asm__("push %rbp; push %rbx; push %r12; push %r13; push %r14; push %r15;"
         "mov %rsp,(%rdi); mov %rsi,%rsp;"
         "pop %r15; pop %r14; pop %r13; pop %r12; pop %rbx; pop %rbp; ret");
}
static void usb_yield(void){usb_switch(&usb_task_sp,usb_caller_sp);}
static void usb_worker(void){
 for(;;){
  usb_work(usb_work_context);
  usb_work=0;usb_work_context=0;
  usb_yield();
 }
}
static void usb_resume(void){
 if(!usb_task_sp){
  /* Six saved registers, return PC, and SysV entry alignment. */
  uintptr_t *frame=usb_stack+8192-8;
  frame[6]=(uintptr_t)usb_worker;
  usb_task_sp=(uintptr_t)frame;
 }
 usb_running=true;
 usb_switch(&usb_caller_sp,usb_task_sp);
 usb_running=false;
}
#endif
