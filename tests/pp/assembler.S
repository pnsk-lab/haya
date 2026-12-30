#if !defined(__ASSEMBLER__) || __ASSEMBLER__ != 1
#error expected assembler input
#endif
#define OFFSET 19
#define LOAD(n) mov $n, %eax # load a constant
#define REG(r) % ## r
#define IMM(n) $ ## n
#define RETURN_VALUE eax

# This comment mentions OFFSET
# 99 is a comment too
.text
.macro increment n
    add $\n, %eax
.endm
.globl read_offset
.type read_offset, @function
read_offset:
    LOAD(OFFSET)
    increment 1
    add IMM(OFFSET), REG(RETURN_VALUE)
    ret
.size read_offset, .-read_offset
.section .rodata
.ascii "$OFFSET"
