.text
.global syle_vmx_enter_raw
.type syle_vmx_enter_raw,@function

/*
 * bool syle_vmx_enter_raw(struct syle_vmx_native_ctx *ctx)
 *
 * Layout of syle_vmx_native_ctx (verified via static_assert in vmx_native.cpp):
 *   0..112:  uint64_t gpr[15]  (0=rax, 8=rbx, 16=rcx, 24=rdx, 32=rsi, 40=rdi,
 *                               48=rbp, 56=r8, 64=r9, 72=r10, 80=r11, 88=r12,
 *                               96=r13, 104=r14, 112=r15)
 *   120:     uint64_t cr2
 *   128:     uint64_t host_cr2
 *   136:     uint32_t resume   (0=VMLAUNCH, non-zero=VMRESUME)
 *   140:     uint32_t status   (0=VMfail, 1=VM-exit, 2=host-VMWRITE fail)
 *   144:     uint8_t  host_gdtr[10]
 *   154:     uint8_t  host_idtr[10]
 */
syle_vmx_enter_raw:
    pushfq
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15
    push %rdi

    /* Save host GDTR/IDTR limits (VM-exit resets both limits to 0xffff) and CR2. */
    sgdt 144(%rdi)
    sidt 154(%rdi)
    mov %cr2,%rax
    mov %rax,128(%rdi)

    /* Program VMCS HOST_RSP (0x6c14) and HOST_RIP (0x6c16). */
    mov $0x6c14,%eax
    vmwrite %rsp,%rax
    jbe .Lvmx_vmwrite_fail

    lea .Lvmx_exit_landing(%rip),%rdx
    mov $0x6c16,%eax
    vmwrite %rdx,%rax
    jbe .Lvmx_vmwrite_fail

    /* Load guest CR2 and GPRs (save ctx pointer in rax until final load). */
    mov 120(%rdi),%rax
    mov %rax,%cr2

    mov 136(%rdi),%eax
    test %eax,%eax

    mov 8(%rdi),%rbx
    mov 16(%rdi),%rcx
    mov 24(%rdi),%rdx
    mov 32(%rdi),%rsi
    mov 48(%rdi),%rbp
    mov 56(%rdi),%r8
    mov 64(%rdi),%r9
    mov 72(%rdi),%r10
    mov 80(%rdi),%r11
    mov 88(%rdi),%r12
    mov 96(%rdi),%r13
    mov 104(%rdi),%r14
    mov 112(%rdi),%r15

    jnz .Ldo_vmresume

    mov 0(%rdi),%rax
    mov 40(%rdi),%rdi
    vmlaunch
    jmp .Lvmx_vmfail

.Ldo_vmresume:
    mov 0(%rdi),%rax
    mov 40(%rdi),%rdi
    vmresume

.Lvmx_vmfail:
    mov (%rsp),%rdi
    mov 128(%rdi),%rax
    mov %rax,%cr2
    movl $0,140(%rdi)
    xor %eax,%eax
    jmp .Lvmx_epilogue

.Lvmx_vmwrite_fail:
    mov (%rsp),%rdi
    movl $2,140(%rdi)
    xor %eax,%eax
    jmp .Lvmx_epilogue

.Lvmx_exit_landing:
    push %rdi
    mov 8(%rsp),%rdi
    mov %rax,0(%rdi)
    mov %rbx,8(%rdi)
    mov %rcx,16(%rdi)
    mov %rdx,24(%rdi)
    mov %rsi,32(%rdi)
    pop %rax
    mov %rax,40(%rdi)
    mov %rbp,48(%rdi)
    mov %r8,56(%rdi)
    mov %r9,64(%rdi)
    mov %r10,72(%rdi)
    mov %r11,80(%rdi)
    mov %r12,88(%rdi)
    mov %r13,96(%rdi)
    mov %r14,104(%rdi)
    mov %r15,112(%rdi)

    /* Capture guest CR2, restore host CR2, GDTR, and IDTR limits. */
    mov %cr2,%rax
    mov %rax,120(%rdi)
    mov 128(%rdi),%rax
    mov %rax,%cr2
    lgdt 144(%rdi)
    lidt 154(%rdi)

    movl $1,136(%rdi)
    movl $1,140(%rdi)
    mov $1,%eax

.Lvmx_epilogue:
    pop %rdi
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    popfq
    ret

.section .note.GNU-stack,"",@progbits
