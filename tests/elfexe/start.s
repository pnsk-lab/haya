# Standalone executable with only text and over-aligned BSS.
.bss
.balign 8192
buffer: .skip 8193

.text
.globl begin
.type begin, @function
begin:
    mov $1, %edi
    lea buffer(%rip), %rsi
    test $8191, %esi
    jne done
    cmpb $0, 8192(%rsi)
    jne done
    movb $1, 8192(%rsi)
    xor %edi, %edi
done:
    mov $60, %eax
    syscall
.section .note.GNU-stack,"",@progbits
