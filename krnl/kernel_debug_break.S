.text
.globl kernel_debug_break
.type kernel_debug_break, @function
.globl kernel_debug_break_return
kernel_debug_break:
    int3
kernel_debug_break_return:
    ret
.size kernel_debug_break, .-kernel_debug_break

.section .note.GNU-stack,"",@progbits
