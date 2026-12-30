/* Standalone QEMU test ROM. Copy the program to RAM so its data is
   writable. Keep CS, DS, ES and SS equal for ordinary C pointers. */
.code16gcc
.section .copy, "ax"
copy:
    cli
    cld
    movw $0xf000, %ax
    movw %ax, %ds
    movw $0x1000, %ax
    movw %ax, %es
    xorw %si, %si
    xorw %di, %di
    movw $0x8000, %cx
    rep movsw
    ljmp $0x1000, $run
run:
    movw %ax, %ds
    movw %ax, %ss
    movl $0xff00, %esp
    xorl %ebp, %ebp
    call main
    testl %eax, %eax
    je pass
    orl $1, %eax
    outl %eax, $0xf4
    hlt
pass:
    movl $120, %eax
    outl %eax, $0xf4
    hlt

.section .reset, "ax"
    ljmp $0xf000, $copy
