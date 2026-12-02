#include "host_ap_native.h"
#include <stdint.h>

void host_ap_prepare_local_cpu(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
    __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
    cr0 |= 0x20;
    cr4 |= 0x600;
    __asm__ volatile("mov %0,%%cr0;mov %1,%%cr4"::"r"(cr0),"r"(cr4):"memory");
}
__attribute__((noreturn)) void host_ap_halt(void) {
    for (;;) __asm__ volatile("cli;hlt" ::: "memory");
}
