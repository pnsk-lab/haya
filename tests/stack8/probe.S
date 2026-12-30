/* Enter with both residues allowed by the 8-byte convention. Check
   that the caller's original stack pointer survives realignment. */
.text
.globl _start
.type _start,@function
_start:
    movq %rsp, %r12
    call exercise
    testl %eax, %eax
    jnz .Lexit
    cmpq %r12, %rsp
    jne .Lfail
    subq $8, %rsp
    call exercise
    addq $8, %rsp
    cmpq %r12, %rsp
    je .Lexit
.Lfail:
    movl $99, %eax
.Lexit:
    movl %eax, %edi
    movl $60, %eax
    syscall
.size _start,.-_start

.globl seventh
.type seventh,@function
seventh:
    movq 8(%rsp), %rax
    ret
.size seventh,.-seventh

/* An MS ABI call must retain its 16-byte boundary and home area. */
.globl firmware
.type firmware,@function
firmware:
    leaq 8(%rsp), %rax
    andl $15, %eax
    jne .Lbad
    movq %rcx, 8(%rsp)
    movq %rdx, 16(%rsp)
    movq %r8, 24(%rsp)
    movq %r9, 32(%rsp)
    movq 40(%rsp), %rax
    ret
.Lbad:
    xorl %eax, %eax
    ret
.size firmware,.-firmware
.section .note.GNU-stack,"",@progbits
