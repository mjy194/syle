/* User-mode build probe: exercise C/C++ code, then exit through Linux.
 * Uses the production linker layout; never executes VMX or privileged code. */
.section .text.entry,"ax"
.global kernel_entry
.type kernel_entry,@function
kernel_entry:
    xor %ebp, %ebp
    and $-16, %rsp
    call cxx_probe
    mov %eax, %edi
    mov $60, %eax
    syscall
    ud2
.size kernel_entry, .-kernel_entry
.section .note.GNU-stack,"",@progbits
