/* Two independent real-mode VPs. Each has private code/data at 1000h and
 * one explicitly shared page at 2000h. DI selects our byte, BP the peer's.
 * No hypercall or host callback participates in the rendezvous. */
.section .rodata.domain_guest,"a",@progbits
.code16
.global probe_guest_start, probe_guest_end
probe_guest_start:
    cmpb $0, 0x2004
    je 2f
    movb $1, 0x2000(%di)
    movl $0x4000000, %ecx
1:  cmpb $1, 0x2000(%bp)
    je 2f
    decl %ecx
    jnz 1b
    hlt
2:  incw 0x1800
    movw 0x1800, %si
    movl $1, %eax
    cpuid
    jmp probe_guest_start
    /* IDTR.base = 1000h. IRQ 40h and 41h count into distinct private words. */
    .org 0x100
    .word 0x1200, 0, 0x1210, 0
    .org 0x200
    incw 0x1802
    iret
    .org 0x210
    incw 0x1804
    iret
probe_guest_end:
.code64
.section .note.GNU-stack,"",@progbits
