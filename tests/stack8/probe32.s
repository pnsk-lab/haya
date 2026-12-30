.code32
.globl _start
_start:
    andl $-16, %esp
    subl $8, %esp
    call main
    movl %eax, %ebx
    movl $1, %eax
    int $0x80

.globl probe
probe:
    leal 4(%esp), %eax
    andl $7, %eax
    jnz .Lbad
    movl 4(%esp), %eax
.Lbad:
    ret
.section .note.GNU-stack,"",@progbits
