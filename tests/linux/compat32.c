/* Freestanding i386 process for the x86-64 Linux guest. The kernel
   supplies its own ELF32 vDSO in the initial stack's auxiliary vector. */
__asm__(".text\n.globl _start\n.type _start,@function\n_start:\n"
        "movl %esp, %eax\nandl $-16, %esp\nsubl $12, %esp\npushl %eax\n"
        "call verify\nmovl %eax, %ebx\nmovl $1, %eax\nint $0x80\nud2\n"
        ".size _start,.-_start\n");

typedef unsigned U32;
struct Header {
    unsigned char ident[16];
    unsigned short type, machine;
    U32 version, entry, phoff, shoff, flags;
    unsigned short size, phentsize, phnum;
};
struct Program { U32 type, off, vaddr, paddr, filesz, memsz, flags, align; };
struct Symbol { U32 name, value, size, attributes; };
struct Time { long long sec, nsec; };

/* Use PT_DYNAMIC and the SysV hash count. Stripped images need not map
   ELF section headers into the process. */
static U32 lookup(U32 base, const char *name) {
    const struct Header *h = (const void *)base;
    if (*(const U32 *)base != 0x464c457f || h->ident[4] != 1 ||
        h->type != 3 || h->machine != 3 || h->phentsize != sizeof(struct Program))
        return 0;
    const struct Program *ph = (const void *)(base + h->phoff);
    const struct Symbol *symbols = 0;
    const char *strings = 0;
    U32 count = 0;
    for (U32 i = 0; i < h->phnum; i++) {
        if (ph[i].type != 2) continue;
        const U32 *d = (const void *)(base + ph[i].vaddr);
        for (; d[0]; d += 2) {
            if (d[0] == 4) count = ((const U32 *)(base + d[1]))[1];
            if (d[0] == 5) strings = (const void *)(base + d[1]);
            if (d[0] == 6) symbols = (const void *)(base + d[1]);
        }
    }
    if (!symbols || !strings) return 0;
    for (U32 i = 1; i < count; i++) {
        const char *s = strings + symbols[i].name;
        U32 j = 0;
        while (s[j] && s[j] == name[j]) j++;
        if (!s[j] && !name[j]) return base + symbols[i].value;
    }
    return 0;
}

static int now(struct Time *ts) {
    int rc;
    __asm__ volatile("int $0x80" : "=a"(rc) : "0"(403), "b"(1), "c"(ts)
                     : "cc", "memory"); /* clock_gettime64(CLOCK_MONOTONIC) */
    return rc;
}

static int ordered(struct Time a, struct Time b) {
    return a.sec < b.sec || (a.sec == b.sec && a.nsec <= b.nsec);
}

int verify(const U32 *stack) {
    const U32 *aux = stack + stack[0] + 2;
    while (*aux++) {} /* skip envp */
    U32 gate = 0, base = 0;
    for (; aux[0]; aux += 2) {
        if (aux[0] == 32) gate = aux[1]; /* AT_SYSINFO */
        if (aux[0] == 33) base = aux[1]; /* AT_SYSINFO_EHDR */
    }
    if (!base || !gate || gate != lookup(base, "__kernel_vsyscall")) return 1;
    int pid;
    __asm__ volatile("call *%1" : "=a"(pid) : "r"(gate), "0"(20) : "cc", "memory");
    if (pid <= 1) return 2;
    int (*clock64)(int, struct Time *) = (void *)lookup(base, "__vdso_clock_gettime64");
    if (!clock64) return 3;
    struct Time a, b, c;
    if (now(&a) || clock64(1, &b) || now(&c)) return 4;
    if (!ordered(a, b) || !ordered(b, c) || b.nsec < 0 || b.nsec >= 1000000000) return 5;
    if (clock64(6, &b) || b.sec < 0 || b.nsec < 0 || b.nsec >= 1000000000) return 6;
    return 0;
}
