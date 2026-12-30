/* The entry point branches to a named local symbol and calls another
   translation unit, with a forward reference to the embedded offsets. */
__asm__(".text\n"
        ".p2align 5\n"
        ".globl transform\n"
        ".type transform,@function\n"
        "transform: testl %edi, %edi\n"
        "  jz .Lskip\n"
        "  pushq %rbp\n"
        "  call adjust@PLT\n"
        "  popq %rbp\n"
        "  addl bias(%rip), %eax\n"
        "  ret\n"
        ".Lskip: movl $17,%eax; ret\n"
        ".size transform, .-transform\n");

extern int transform(int);
extern int (*apply)(int);
extern unsigned char bytes[];
extern int scratch;
static volatile int bias __attribute__((used));

asm(".data; .balign 8; .global apply; .type apply, @object\n"
    "apply: .quad transform\n"
    ".size apply, 8\n"
    ".bss; .globl scratch; .p2align 2; scratch: .zero 4\n"
    ".section .rodata\n"
    ".weak bytes; bytes: .byte 13, 0x81, -2; .short 0x0201\n"
    ".size bytes, . - bytes\n"
    ".text\n"
    ".hidden tail\n"
    ".globl tail\n"
    "tail: jmp adjust\n");
extern int tail(int);

int main(void) {
    bias = 3;
    if ((unsigned long)transform & 31) return 1;
    if (apply != transform || apply(4) != 11 || transform(0) != 17) return 2;
    if (bytes[0] != 13 || bytes[1] != 129 || bytes[2] != 254 ||
        bytes[3] != 1 || bytes[4] != 2) return 3;
    if (scratch || tail(19) != 38) return 4;
    scratch = 1;
    return scratch != 1;
}
