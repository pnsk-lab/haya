/* Check encodings without executing this register and memory matrix. */
void packet(void) {
    asm("rep; nop\n\t"
        "lock addw $0x1234,(%rcx); xaddl %r10d,(%r11)\n\t"
        "addb %dil, -128(%r12,%r13,1); adcq %r11,%r8\n\t"
        "movb $255,%sil; movsbw %bl,%dx; movzbl %bpl,%eax\n\t"
        "sarw $1,%r8w; rorb %cl,%r10b; shlq $5, 1(%rsp)\n\t"
        "bswapq %rax; setnge %r8b; cmovbeq %rbx, %r13\n\t"
        "movabsq $0x123456789abcdef0, %r12; movl $-1,%r9d\n\t"
        "push %r10; popq %r14; xchg %eax,%eax; xchgq %rax,%r9\n\t"
        "leal 128(%r13,%r14,8),%edi; btrl $3, (%rdi)\n\t"
        "movsd (%rbx), %xmm9; addsd %xmm15, %xmm9\n\t"
        "movss %xmm8, 8(%r12); xorps %xmm0,%xmm11 # comment");
}
