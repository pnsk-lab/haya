/* The asm branches in the disconnected loop have no live incoming edge.
   A label whose address escaped to a static table is a separate root. */
extern int unreachable_reference(void);

static __attribute__((noinline)) int dispatch(int n) {
    static void *const entries[] = { &&valid, &&escape };
    goto *entries[n < 0];

dead:
    asm goto ("jmp %l[output]" : "+r"(n) : : : output);
    asm goto ("jmp %l[cold]" : : : : cold);
    goto dead;
output:
    n = unreachable_reference();
cold:
    asm volatile ("not_an_instruction");
    goto dead;

valid:
    asm goto ("testl %0, %0; jz %l[zero]" : : "r"(n) : "cc" : zero);
    asm goto ("addl $5, %0; jmp %l[added]" : "+r"(n) : : "cc" : added);
    return -1;
added:
    return n;
zero:
    return 17;
escape:
    return 23;
}

int main(void) {
    return dispatch(0) != 17 || dispatch(-1) != 23 || dispatch(4) != 9;
}
