/* PIC startup code can use a symbolic immediate in an inlined RIP-relative
   address calculation when a forced header hides external declarations. */
extern unsigned char bytes[];
extern int exported __attribute__((visibility("default")));

static __inline__ __attribute__((always_inline)) unsigned char *address(unsigned char *p) {
    __asm__("leaq %c1(%%rip), %0" : "=r"(p) : "i"(p));
    return p;
}

_Pragma("GCC visibility push(default)")
int visible;
#pragma GCC visibility push(internal)
int private_count;
#pragma GCC visibility pop
#pragma GCC visibility push(protected)
int sealed;
#pragma GCC visibility pop
#pragma GCC visibility pop

unsigned char *lookup(void) {
    return address(bytes + 3);
}

#pragma GCC visibility pop

unsigned char bytes[] = { 0, 0, 0, 41 };
int exported = 1;

int main(void) {
    return lookup() != bytes + 3 || *lookup() + exported + visible + private_count + sealed != 42;
}
