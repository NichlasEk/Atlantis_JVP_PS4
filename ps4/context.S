// SysV x86-64 callee-saved registers and floating-point control state.
.text
.globl ps4_swap_context
.type ps4_swap_context,@function
ps4_swap_context:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, (%rdi)
    stmxcsr 8(%rdi)
    fnstcw 12(%rdi)
    mov (%rsi), %rsp
    ldmxcsr 8(%rsi)
    fldcw 12(%rsi)
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    ret
.section .note.GNU-stack,"",@progbits
