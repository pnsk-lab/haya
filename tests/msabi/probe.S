/* Use every home slot, including for a call without any arguments. */
.text
.globl touch
.type touch,@function
touch:
    leaq 8(%rsp), %rax
    testl $15, %eax
    jne .Lbad
    movq $31, 8(%rsp)
    movq $32, 16(%rsp)
    movq $33, 24(%rsp)
    movq $34, 32(%rsp)
    movl $7, %eax
    ret
.Lbad:
    xorl %eax, %eax
    ret
.size touch,.-touch

.globl regs
.type regs,@function
regs:
    leaq (%rcx,%rdx), %rax
    addq %r8, %rax
    addq %r9, %rax
    addq 40(%rsp), %rax
    addq 48(%rsp), %rax
    ret
.size regs,.-regs

/* Enter the MS function from SysV, checking all extra nonvolatile
   registers survive its call to a SysV function that destroys them. */
.globl preserved
.type preserved,@function
preserved:
    subq $40, %rsp
    movq $42, %rsi
    movq $53, %rdi
    .irp n,6,7,8,9,10,11,12,13,14,15
    pcmpeqb %xmm\n, %xmm\n
    .endr
    movq $31, %rcx
    call reverse
    cmpq $43, %rax
    jne .Lfail
    cmpq $42, %rsi
    jne .Lfail
    cmpq $53, %rdi
    jne .Lfail
    .irp n,6,7,8,9,10,11,12,13,14,15
    pmovmskb %xmm\n, %eax
    cmpl $65535, %eax
    jne .Lfail
    .endr
    movl $1, %eax
    jmp .Lout
.Lfail:
    xorl %eax, %eax
.Lout:
    addq $40, %rsp
    ret
.size preserved,.-preserved

.globl clobber
.type clobber,@function
clobber:
    movq %rdi, %rax
    xorl %edi, %edi
    xorl %esi, %esi
    .irp n,6,7,8,9,10,11,12,13,14,15
    pxor %xmm\n, %xmm\n
    .endr
    ret
.size clobber,.-clobber
.section .note.GNU-stack,"",@progbits
