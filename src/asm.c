#include "named.h"
#include "cfi.h"

/* -S is a view of the same native code used by -c. Recover instruction
   boundaries and branch targets before printing a function. A region the
   printer doesn't recognize is still expressible as bytes and relocations. */
typedef struct {
    Buf out;
    const char **names;
    const char *branch_prefix;
    Section *section;
    Vec *fragments;
    Vec targets;   /* GNU &&label symbols inside functions */
    int fi, ti, ri;
    bool split_text; /* DWARF uses local entry labels after splitting .text */
    bool exact;    /* DWARF locations depend on the native instruction sizes */
} Listing;

static int by_address(const void *a, const void *b) {
    const Symbol *x = *(void *const *)a, *y = *(void *const *)b;
    if (x->value != y->value)
        return x->value < y->value ? -1 : 1;
    /* Zero-size definitions may precede an allocation at the same offset
       even if the allocated symbol had an earlier extern declaration. */
    if ((!x->size) != (!y->size))
        return x->size ? 1 : -1;
    return x->index - y->index;
}

static int by_offset(const void *a, const void *b) {
    const Reloc *x = *(void *const *)a, *y = *(void *const *)b;
    return (x->offset > y->offset) - (x->offset < y->offset);
}

static const char *quoted_name(const char *name) {
    bool quote = *name == '$' || (*name >= '0' && *name <= '9');
    for (const char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < ' ' || c == '"' || c == '\\')
            fatal("invalid symbol name in assembly output");
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$'))
            quote = true;
    }
    return quote ? format("\"%s\"", name) : name;
}

static const char *asm_name(Map *seen, Symbol *s) {
    const char *name = s->name;
    if (s->local && (!*name || s->kind == SYM_SECTION || map_get(seen, name))) {
        name = format(".Lhaya.sym.%d", s->index);
        while (map_get(seen, name))
            name = format("%s.", name);
    }
    map_set(seen, name, s);
    return quoted_name(name);
}

static void verbatim(Buf *out, const char *text) {
    size_t len = strlen(text);
    append(out, text, len);
    if (!len || text[len - 1] != '\n') byte(out, '\n');
}

/* Raw GNU asm can introduce labels that are absent from the symbol table. */
static void avoid_labels(Listing *a, const char *text) {
    while ((text = strstr(text, a->branch_prefix))) {
        const char *start = text;
        text += strlen(a->branch_prefix);
        while (*text == '.') text++;
        a->branch_prefix = format("%s.", copystr(start, (size_t)(text - start)));
    }
}

static Reloc *reloc_at(Listing *a, int i) {
    Vec *v = &a->section->relocs;
    return i < v->len ? v->data[i] : NULL;
}

static const char *reloc_type(int type) {
    switch (type) {
    case REL_64: return "64";
    case REL_32: return "32";
    case REL_32S: return "32S";
    case REL_PC32: return "PC32";
    case REL_PC64: return "PC64";
    case REL_PLT32: return "PLT32";
    case REL_TPOFF32: return "TPOFF32";
    case REL_TPOFF64: return "TPOFF64";
    case REL_GOTTPOFF: return "GOTTPOFF";
    case REL_GOTPCREL: return "GOTPCREL";
    case REL_GOTPCRELX: return "GOTPCRELX";
    case REL_REX_GOTPCRELX: return "REX_GOTPCRELX";
    default: fatal("cannot print relocation type %d in assembly", type);
    }
}

static const char hex[] = "0123456789abcdef";

static void bytes(Buf *out, const unsigned char *p, size_t n) {
    if (n > 1 && !p[n - 1]) {
        size_t i = 0;
        while (i < n - 1 && ((p[i] >= 32 && p[i] < 127) ||
               p[i] == '\n' || p[i] == '\t' || p[i] == '\r'))
            i++;
        if (i == n - 1) {
            prints(out, "\t.asciz \"");
            for (i = 0; i < n - 1; i++) {
                if (p[i] == '\n') prints(out, "\\n");
                else if (p[i] == '\t') prints(out, "\\t");
                else if (p[i] == '\r') prints(out, "\\r");
                else {
                    if (p[i] == '"' || p[i] == '\\') byte(out, '\\');
                    byte(out, p[i]);
                }
            }
            prints(out, "\"\n");
            return;
        }
    }
    for (size_t i = 0; i < n;) {
        size_t z = i;
        while (z < n && !p[z]) z++;
        if (z == n || z - i >= 4) {
            prints(out, "\t.zero %zu\n", z - i);
            i = z;
            continue;
        }
        char row[sizeof("\t.byte ") + 12 * 6];
        char *s = stpcpy(row, "\t.byte ");
        for (int j = 0; j < 12 && i < n; j++) {
            if (j) {
                if (!p[i] && (i + 1 == n || !p[i + 1])) break;
                *s++ = ',';
                *s++ = ' ';
            }
            unsigned v = p[i++];
            *s++ = '0';
            *s++ = 'x';
            *s++ = hex[v >> 4];
            *s++ = hex[v & 15];
        }
        *s++ = '\n';
        append(out, row, (size_t)(s - row));
    }
}

static void data(Listing *a, size_t pos, size_t end) {
    const unsigned char *p = a->section->buf.data;
    while (pos < end) {
        Reloc *r = reloc_at(a, a->ri);
        if (!r || r->offset >= end) {
            bytes(&a->out, p + pos, end - pos);
            break;
        }
        if (r->offset < pos)
            fatal("overlapping relocations in assembly output");
        bytes(&a->out, p + pos, r->offset - pos);
        pos = r->offset;
        a->ri++;
        size_t word = (r->type == REL_64 || r->type == REL_TPOFF64) ? 8 :
                      (r->type == REL_32 || r->type == REL_TPOFF32) ? 4 : 0;
        const char *suffix = "";
        if (word && end - pos >= word) {
            prints(&a->out, "\t.%s ", word == 8 ? "quad" : "long");
            pos += word;
            if (r->type == REL_TPOFF32 || r->type == REL_TPOFF64)
                suffix = "@TPOFF";
        } else {
            prints(&a->out, "\t.reloc ., R_X86_64_%s, ", reloc_type(r->type));
        }
        /* debug.c records the start PC as a section base plus an offset.
           A section switch can move the entry, but the line program
           inside that function still has its original byte distances. */
        if (a->split_text && r->sym && r->sym->kind == SYM_SECTION &&
            r->sym->sec == SEC_TEXT && r->type == REL_64) {
            prints(&a->out, "%s%zu.entry\n", a->branch_prefix, (size_t)r->addend);
            continue;
        }
        prints(&a->out, "%s%s", r->sym ? a->names[r->sym->index] : "0", suffix);
        if (r->addend)
            prints(&a->out, "%+ld", (long)r->addend);
        byte(&a->out, '\n');
    }
}

/* The decoder knows the x86 forms generated in x64.c. Registers in the
   output follow GNU AT&T conventions: source first, destination last. */
static const char *gp(int n, int size) {
    static const char *const names[][16] = {
        {"%al","%cl","%dl","%bl","%spl","%bpl","%sil","%dil",
         "%r8b","%r9b","%r10b","%r11b","%r12b","%r13b","%r14b","%r15b"},
        {"%ax","%cx","%dx","%bx","%sp","%bp","%si","%di",
         "%r8w","%r9w","%r10w","%r11w","%r12w","%r13w","%r14w","%r15w"},
        {"%eax","%ecx","%edx","%ebx","%esp","%ebp","%esi","%edi",
         "%r8d","%r9d","%r10d","%r11d","%r12d","%r13d","%r14d","%r15d"},
        {"%rax","%rcx","%rdx","%rbx","%rsp","%rbp","%rsi","%rdi",
         "%r8","%r9","%r10","%r11","%r12","%r13","%r14","%r15"}
    };
    return names[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3][n];
}

static const char *const xmm[] = {
    "%xmm0","%xmm1","%xmm2","%xmm3","%xmm4","%xmm5","%xmm6","%xmm7",
    "%xmm8","%xmm9","%xmm10","%xmm11","%xmm12","%xmm13","%xmm14","%xmm15"
};
static const char *const cond[] = {
    "o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"
};
static const char *const arith[] = {"add","or","adc","sbb","and","sub","xor","cmp"};
static const char *const widths[] = {"","b","w","","l","","","","q"};

typedef struct {
    Listing *a;
    Buf *out;
    unsigned char *marks;
    size_t begin, pos, end;
    int ri;
    bool bad;
} Decoder;

static uint64_t take(Decoder *d, int n) {
    uint64_t value = 0;
    if (d->end - d->pos < (size_t)n) {
        d->bad = true;
        return 0;
    }
    memcpy(&value, d->a->section->buf.data + d->pos, (size_t)n);
    d->pos += (size_t)n;
    return value;
}

static int next_byte(Decoder *d) {
    if (d->pos >= d->end) {
        d->bad = true;
        return 0;
    }
    return d->a->section->buf.data[d->pos++];
}

static long signed_value(Decoder *d, int n) {
    if (n == 1) return (int8_t)next_byte(d);
    uint64_t v = take(d, n);
    return n == 2 ? (int16_t)v : (int32_t)v;
}

static void text(Buf *out, const char *s) {
    append(out, s, strlen(s));
}

/* Build signed decimal digits backwards immediately before a suffix. */
static char *decimal(char *end, long value) {
    unsigned long n = value < 0 ? -(unsigned long)value : (unsigned long)value;
    do {
        unsigned long q = n / 10;
        *--end = '0' + (n - q * 10);
        n = q;
    } while (n);
    if (value < 0) *--end = '-';
    return end;
}

static bool line(Decoder *d, const char *op, int width, const char *src, const char *dst) {
    if (!op)
        return false;
    Buf *out = d->out;
    if (out) {
        /* Emit the common instruction shapes directly, allowing space
           for a width suffix, two separators and a final newline. */
        size_t n = strlen(op) + (src ? strlen(src) : 0) + (dst ? strlen(dst) : 0);
        reserve(out, n + 5);
        char *start = (char *)out->data + out->len;
        char *p = stpcpy(start, op);
        if (width) *p++ = widths[width][0];
        if (src) {
            *p++ = ' ';
            p = stpcpy(p, src);
        }
        if (dst) {
            *p++ = ',';
            *p++ = ' ';
            p = stpcpy(p, dst);
        }
        *p++ = '\n';
        out->len += (size_t)(p - start);
    }
    return true;
}

static bool constant(Decoder *d, const char *op, int width, long value, const char *dst) {
    if (!d->out) return true;
    char buf[24];
    buf[sizeof(buf) - 1] = 0;
    char *p = decimal(buf + sizeof(buf) - 1, value);
    *--p = '$';
    return line(d, op, width, p, dst);
}

static bool immediate(Decoder *d, const char *op, int width, int len, const char *dst) {
    /* Kernel addresses use a sign-extended imm32. In particular, movq
       $symbol, %reg must keep the link address independent of RIP. */
    if (width == 8 && len == 4) {
        Reloc *r = reloc_at(d->a, d->ri);
        if (r && r->offset == d->pos && r->type == REL_32S && r->sym) {
            d->ri++;
            take(d, len);
            if (d->out) {
                prints(d->out, "%sq $%s", op, d->a->names[r->sym->index]);
                if (r->addend) prints(d->out, "%+ld", (long)r->addend);
                prints(d->out, ", %s\n", dst);
            }
            return true;
        }
    }
    return constant(d, op, width, signed_value(d, len), dst);
}

static void local_label(Decoder *d, long target, bool definition) {
    char buf[24];
    char *end = buf + sizeof(buf);
    *--end = '\n';
    if (definition) *--end = ':';
    char *p = decimal(end, target);
    text(d->out, d->a->branch_prefix);
    append(d->out, p, (size_t)(buf + sizeof(buf) - p));
}

static bool branch(Decoder *d, int op) {
    bool near = op >= 0x0f80 || op == 0xe9 || op == 0xe8;
    long delta = signed_value(d, near ? 4 : 1);
    long target = (long)d->pos + delta;
    if (target < (long)d->begin || target >= (long)d->end)
        return false;
    d->marks[(size_t)target - d->begin] |= 2;
    if (d->out) {
        if (op == 0xe8) {
            text(d->out, "call ");
        } else {
            if (d->a->exact && near) text(d->out, "{disp32} ");
            byte(d->out, 'j');
            text(d->out, op == 0xe9 || op == 0xeb ? "mp" : cond[op & 15]);
            byte(d->out, ' ');
        }
        local_label(d, target, false);
    }
    return true;
}

/* Haya's RIP-relative fields refer to the next instruction. Handle the
   addend as part of this encoding, not as a second displacement. */
static const char *relative(Decoder *d, bool call) {
    Reloc *r = reloc_at(d->a, d->ri);
    if (!r || !r->sym || r->offset != d->pos || r->addend != -4 ||
        (call ? r->type != REL_PLT32 : r->type != REL_PC32 &&
         r->type != REL_REX_GOTPCRELX && r->type != REL_GOTPCRELX &&
         r->type != REL_GOTPCREL && r->type != REL_GOTTPOFF))
        return NULL;
    d->ri++;
    take(d, 4);
    if (!d->out)
        return "";
    const char *name = d->a->names[r->sym->index];
    if (call)
        return r->sym->local ? name : format("%s@PLT", name);
    const char *suffix = r->type == REL_PC32 ? "" :
                         r->type == REL_GOTTPOFF ? "@GOTTPOFF" : "@GOTPCREL";
    return format("%s%s(%%rip)", name, suffix);
}

static const char *x87(int op, int modrm) {
    if (modrm >= 0xc0) {
        /* GNU's no-operand popping subtract/divide use the reverse of
           Intel's mnemonic convention. */
        switch (op * 256 + modrm) {
        case 0xd8c9: return "fmul %st(1), %st";
        case 0xd8f1: return "fdiv %st(1), %st";
        case 0xd9c0: return "fld %st(0)";
        case 0xd9c9: return "fxch %st(1)";
        case 0xd9e0: return "fchs";
        case 0xd9e1: return "fabs";
        case 0xd9e5: return "fxam";
        case 0xd9e8: return "fld1";
        case 0xd9ee: return "fldz";
        case 0xd9fa: return "fsqrt";
        case 0xd9fd: return "fscale";
        case 0xddd8: return "fstp %st(0)";
        case 0xddd9: return "fstp %st(1)";
        case 0xdec1: return "faddp";
        case 0xdec9: return "fmulp";
        case 0xdee1: return "fsubp";
        case 0xdee9: return "fsubrp";
        case 0xdef1: return "fdivp";
        case 0xdef9: return "fdivrp";
        case 0xdfe0: return "fnstsw %ax";
        case 0xdfe8: return "fucomip %st(0), %st";
        case 0xdfe9: return "fucomip %st(1), %st";
        default: return NULL;
        }
    }
    switch (op * 16 + ((modrm >> 3) & 7)) {
    case 0xd80: return "fadds";
    case 0xd81: return "fmuls";
    case 0xd84: return "fsubs";
    case 0xd90: return "flds";
    case 0xd93: return "fstps";
    case 0xd95: return "fldcw";
    case 0xd97: return "fnstcw";
    case 0xdb0: return "fildl";
    case 0xdb5: return "fldt";
    case 0xdb7: return "fstpt";
    case 0xdc1: return "fmull";
    case 0xdd0: return "fldl";
    case 0xdd3: return "fstpl";
    case 0xdf5: return "fildq";
    case 0xdf7: return "fistpq";
    default: return NULL;
    }
}

static bool simd(Decoder *d, int op, int prefix, int size, int r, int b, const char *mem) {
    const char *src = mem ? mem : xmm[b];
    const char *dst = xmm[r];
    /* Arithmetic on complex values uses both lanes. The mandatory prefix
       chooses packed or scalar mode independently of the element width. */
    bool scalar = prefix == 0xf2 || prefix == 0xf3;
    bool dbl = prefix == 0xf2 || prefix == 0x66;
    if (op == 0x0f10 || op == 0x0f11) {
        const char *mn = scalar ? (dbl ? "movsd" : "movss") : (dbl ? "movupd" : "movups");
        return op == 0x0f10 ? line(d, mn, 0, src, dst) : line(d, mn, 0, dst, src);
    }
    const char *reg = mem ? mem : gp(b, size);
    const char *mn;
    switch (op) {
    case 0x0f28: return !scalar && line(d, dbl ? "movapd" : "movaps", 0, src, dst);
    case 0x0f2a: return scalar && line(d, dbl ? "cvtsi2sd" : "cvtsi2ss", size, reg, dst);
    case 0x0f2c: return scalar && line(d, dbl ? "cvttsd2si" : "cvttss2si", size, src, gp(r, size));
    case 0x0f2e: return !scalar && line(d, dbl ? "ucomisd" : "ucomiss", 0, src, dst);
    case 0x0f51: mn = "sqrt"; break;
    case 0x0f54: return !scalar && line(d, dbl ? "andpd" : "andps", 0, src, dst);
    case 0x0f57: return !scalar && line(d, dbl ? "xorpd" : "xorps", 0, src, dst);
    case 0x0f58: mn = "add"; break;
    case 0x0f59: mn = "mul"; break;
    case 0x0f5a:
        if (scalar) return line(d, dbl ? "cvtsd2ss" : "cvtss2sd", 0, src, dst);
        return line(d, dbl ? "cvtpd2ps" : "cvtps2pd", 0, src, dst);
    case 0x0f5c: mn = "sub"; break;
    case 0x0f5e: mn = "div"; break;
    case 0x0f6e: return prefix == 0x66 && line(d, size == 8 ? "movq" : "movd", 0, reg, dst);
    case 0x0f7e: return prefix == 0x66 && line(d, size == 8 ? "movq" : "movd", 0, dst, reg);
    default: return false;
    }
    if (d->out)
        prints(d->out, "%s%c%c %s, %s\n", mn, scalar ? 's' : 'p', dbl ? 'd' : 's', src, dst);
    return true;
}

static bool instruction(Decoder *d) {
    size_t start = d->pos;
    int op = next_byte(d), pre = 0, rex = 0;
    if (op == 0x2e) {
        /* GAS discards a segment qualifier on a direct CALL mnemonic. */
        if (d->out) prints(d->out, "\t.byte 0x2e\n");
        op = next_byte(d);
        if (op != 0xe8) return false;
    }
    /* TLS addressing starts by loading the thread pointer via FS:0. */
    if (op == 0x64) {
        rex = next_byte(d);
        if ((rex != 0x48 && rex != 0x4c) || next_byte(d) != 0x8b)
            return false;
        int mr = next_byte(d);
        if ((mr & 0xc7) != 4 || next_byte(d) != 0x25 || take(d, 4))
            return false;
        int dst = ((mr >> 3) & 7) + ((rex & 4) << 1);
        if (d->out) prints(d->out, "\tmovq %%fs:0, %s\n", gp(dst, 8));
        return true;
    }
    bool lock = false;
    for (int i = 0; i < 2; i++) {
        if (op == 0xf0) lock = true;
        else if (op == 0x66 || op == 0xf2 || op == 0xf3) pre = op;
        else break;
        op = next_byte(d);
    }
    if (op >= 0x40 && op <= 0x4f) {
        rex = op;
        op = next_byte(d);
    }
    if (op == 0x0f) op = 0x0f00 + next_byte(d);
    int width = (rex & 8) ? 8 : pre == 0x66 ? 2 : 4;
    int ext = (rex & 1) << 3;
    if (d->out) {
        byte(d->out, '\t');
        if (lock) text(d->out, "lock ");
    }

    if (op == 0xe8 || op == 0xe9) {
        Reloc *r = reloc_at(d->a, d->ri);
        if (!r || r->offset != d->pos)
            return branch(d, op);
        const char *target = relative(d, true);
        return target && line(d, op == 0xe8 ? "call" : "jmp", 0, target, NULL);
    }
    if ((op >= 0x70 && op <= 0x7f) || (op >= 0xf80 && op <= 0xf8f) || op == 0xeb)
        return branch(d, op);
    if (op < 0x40 && (op & 7) == 5)
        return immediate(d, arith[op >> 3], width, width == 2 ? 2 : 4, gp(0, width));
    if ((op & ~15) == 0x50)
        return line(d, op < 0x58 ? "push" : "pop", 8, gp((op & 7) + ext, 8), NULL);
    if ((op & ~7) == 0xb8) {
        uint64_t v = take(d, width);
        if (!d->out) return true;
        char buf[20];
        char *p = buf + sizeof(buf);
        *--p = 0;
        do {
            *--p = hex[v & 15];
            v >>= 4;
        } while (v);
        *--p = 'x';
        *--p = '0';
        *--p = '$';
        return line(d, width == 8 ? "movabs" : "mov", width, p, gp((op & 7) + ext, width));
    }
    if ((op & ~7) == 0x0fc8)
        return line(d, "bswap", width, gp((op & 7) + ext, width), NULL);
    if (pre == 0xf3 && (op == 0xa4 || op == 0xa5 || op == 0xaa || op == 0xab))
        return line(d, op < 0xaa ? "rep movs" : "rep stos", (op & 1) ? width : 1, NULL, NULL);
    switch (op) {
    case 0x90: return line(d, pre == 0xf3 ? "pause" : "nop", 0, NULL, NULL);
    case 0x98: return line(d, width == 8 ? "cltq" : "cwtl", 0, NULL, NULL);
    case 0x99: return line(d, width == 8 ? "cqto" : "cltd", 0, NULL, NULL);
    case 0xc3: return line(d, "ret", 0, NULL, NULL);
    case 0xc9: return line(d, "leave", 0, NULL, NULL);
    case 0xcc: return line(d, "int3", 0, NULL, NULL);
    case 0xfc: return line(d, "cld", 0, NULL, NULL);
    case 0x0f01: return next_byte(d) == 0xf9 && line(d, "rdtscp", 0, NULL, NULL);
    case 0x0f05: return line(d, "syscall", 0, NULL, NULL);
    case 0x0f0b: return line(d, "ud2", 0, NULL, NULL);
    case 0x0f1e: return pre == 0xf3 && next_byte(d) == 0xfa && line(d, "endbr64", 0, NULL, NULL);
    case 0x0f31: return line(d, "rdtsc", 0, NULL, NULL);
    case 0x0fa2: return line(d, "cpuid", 0, NULL, NULL);
    }

    int mr = next_byte(d), mod = mr >> 6, sub = (mr >> 3) & 7;
    int r = sub + ((rex & 4) << 1), b = (mr & 7) + ext;
    const char *mem = NULL;
    char addr[80];
    if (mod == 0 && (mr & 7) == 5) {
        mem = relative(d, false);
        if (!mem) return false;
    } else if (mod != 3) {
        int index = -1, scale = 1;
        if ((mr & 7) == 4) {
            int sib = next_byte(d);
            b = (sib & 7) + ext;
            if (!mod && (sib & 7) == 5)
                return false;
            int ix = ((sib >> 3) & 7) + ((rex & 2) << 2);
            if (ix != 4)
                index = ix;
            scale = 1 << (sib >> 6);
        }
        Reloc *tls = mod == 2 && index < 0 ? reloc_at(d->a, d->ri) : NULL;
        if (tls && tls->offset == d->pos && tls->type == REL_TPOFF32 && tls->sym) {
            d->ri++;
            take(d, 4);
            if (op != 0x8d || width != 8) return false;
            if (d->out) {
                prints(d->out, "leaq %s@TPOFF", d->a->names[tls->sym->index]);
                if (tls->addend) prints(d->out, "%+ld", (long)tls->addend);
                prints(d->out, "(%s), %s\n", gp(b, 8), gp(r, 8));
            }
            return true;
        }
        long disp = mod ? signed_value(d, mod == 1 ? 1 : 4) : 0;
        mem = addr;
        if (d->out) {
            /* Leave space before the register pair for the displacement. */
            char *p = addr + 24;
            mem = disp || index >= 0 ? decimal(p, disp) : p;
            *p++ = '(';
            p = stpcpy(p, gp(b, 8));
            if (index >= 0) {
                *p++ = ',';
                p = stpcpy(p, gp(index, 8));
                *p++ = ',';
                *p++ = '0' + scale;
            }
            *p++ = ')';
            *p = 0;
        }
    }
    if (op >= 0xd8 && op <= 0xdf)
        return line(d, x87(op, mr), 0, mem, NULL);
    if (op == 0x0f18) {
        static const char *const hints[] = {"prefetchnta","prefetcht0","prefetcht1","prefetcht2"};
        return mem && sub < 4 && line(d, hints[sub], 0, mem, NULL);
    }
    if ((op >= 0x0f10 && op <= 0x0f3f) || (op >= 0x0f50 && op <= 0x0f7e))
        return simd(d, op, pre, (rex & 8) ? 8 : 4, r, b, mem);
    if ((op < 0x40 && !(op & 1)) || op == 0x80 || op == 0x84 || op == 0x86 ||
        op == 0x88 || op == 0x8a || op == 0xc6 || op == 0xf6 ||
        op == 0x0fb0 || op == 0x0fc0)
        width = 1;
    const char *reg = gp(r, width);
    const char *arg = mem ? mem : gp(b, width);
    if (op < 0x40 && (op & 7) < 4)
        return line(d, arith[op >> 3], width, (op & 2) ? arg : reg, (op & 2) ? reg : arg);
    if ((op & ~15) == 0x0f90) {
        if (d->out)
            prints(d->out, "set%s %s\n", cond[op & 15], mem ? mem : gp(b, 1));
        return true;
    }
    if ((op & ~15) == 0x0f40) {
        if (d->out)
            prints(d->out, "cmov%s%s %s, %s\n", cond[op & 15], widths[width], arg, reg);
        return true;
    }
    switch (op) {
    case 0x63: return line(d, "movslq", 0, mem ? mem : gp(b, 4), reg);
    case 0x69: case 0x6b: {
        long k = signed_value(d, op == 0x69 ? 4 : 1);
        if (d->out) prints(d->out, "imul%s $%ld, %s, %s\n", widths[width], k, arg, reg);
        return true;
    }
    case 0x80: case 0x81: case 0x83:
        /* The backend reserves imm32 for late frame-alignment patches.
           GAS would shorten a small constant to imm8, shifting every
           following line record. Preserve this uncommon encoding verbatim. */
        if (op == 0x81 && d->a->exact && width != 2) {
            long v = signed_value(d, 4);
            if (d->out) {
                if (v >= -128 && v <= 127) {
                    prints(d->out, "# %s%s $%ld, %s\n", arith[sub], widths[width], v, arg);
                    bytes(d->out, d->a->section->buf.data + start, d->pos - start);
                } else {
                    constant(d, arith[sub], width, v, arg);
                }
            }
            return true;
        }
        return immediate(d, arith[sub], width, op != 0x81 ? 1 : width == 2 ? 2 : 4, arg);
    case 0x84: case 0x85: return line(d, "test", width, reg, arg);
    case 0x86: case 0x87: return line(d, "xchg", width, reg, arg);
    case 0x88: case 0x89: return line(d, "mov", width, reg, arg);
    case 0x8a: case 0x8b: return line(d, "mov", width, arg, reg);
    case 0x8d: return mem && line(d, "lea", width, mem, reg);
    case 0xc1: case 0xd1: case 0xd3: {
        static const char *const ops[] = {"rol","ror","rcl","rcr","shl","shr",NULL,"sar"};
        if (!ops[sub]) return false;
        if (op != 0xc1)
            return line(d, ops[sub], width, op == 0xd1 ? "$1" : "%cl", arg);
        return constant(d, ops[sub], width, next_byte(d), arg);
    }
    case 0xc6: case 0xc7:
        return !sub && immediate(d, "mov", width, width == 8 ? 4 : width, arg);
    case 0xf6: case 0xf7: {
        static const char *const ops[] = {NULL,NULL,"not","neg","mul","imul","div","idiv"};
        if (!sub)
            return immediate(d, "test", width, width == 8 ? 4 : width, arg);
        return line(d, ops[sub], width, arg, NULL);
    }
    case 0xff:
        if (sub <= 1) return line(d, sub == 0 ? "inc" : "dec", width, arg, NULL);
        if (sub == 6 && mem) return line(d, "push", 8, mem, NULL);
        if (sub != 2 && sub != 4) return false;
        if (d->out) prints(d->out, "%s *%s\n", sub == 2 ? "call" : "jmp", mem ? mem : gp(b, 8));
        return true;
    case 0x0fa4: case 0x0fa5: case 0x0fac: case 0x0fad: {
        int k = (op & 1) ? -1 : next_byte(d);
        if (d->out) {
            prints(d->out, "%s%s ", op & 8 ? "shrd" : "shld", widths[width]);
            if (k < 0) prints(d->out, "%%cl");
            else prints(d->out, "$%d", k);
            prints(d->out, ", %s, %s\n", reg, arg);
        }
        return true;
    }
    case 0x0fae: return line(d, mr == 0xf0 ? "mfence" : mr == 0xe8 ? "lfence" :
                             mr == 0xf8 ? "sfence" : NULL, 0, NULL, NULL);
    case 0x0faf: return line(d, "imul", width, arg, reg);
    case 0x0fb0: case 0x0fb1: return line(d, "cmpxchg", width, reg, arg);
    case 0x0fb6: case 0x0fb7: case 0x0fbe: case 0x0fbf: {
        int w = (op & 1) ? 2 : 1;
        if (d->out)
            prints(d->out, "mov%s%s%s %s, %s\n", (op & 8) ? "s" : "z", widths[w],
                   widths[width], mem ? mem : gp(b, w), reg);
        return true;
    }
    case 0x0fb8: return pre == 0xf3 && line(d, "popcnt", width, arg, reg);
    case 0x0fba: return sub == 5 && immediate(d, "bts", width, 1, arg);
    case 0x0fbc: return line(d, pre == 0xf3 ? "tzcnt" : "bsf", width, arg, reg);
    case 0x0fbd: return line(d, pre == 0xf3 ? "lzcnt" : "bsr", width, arg, reg);
    case 0x0fc0: case 0x0fc1: return line(d, "xadd", width, reg, arg);
    default: return false;
    }
}

static AsmFragment *fragment_at(Listing *a, int i) {
    return i < a->fragments->len ? a->fragments->data[i] : NULL;
}

/* A computed goto can take the address of a jump target even if no
   ordinary branch refers to it. Emit all labels at this boundary. */
static void targets(Listing *a, size_t pos) {
    while (a->ti < a->targets.len) {
        Symbol *s = a->targets.data[a->ti];
        if (s->value > pos) break;
        if (s->value < pos)
            fatal("label '%s' is not at an instruction boundary", s->name);
        prints(&a->out, "%s:\n", a->names[s->index]);
        a->ti++;
    }
}

static bool function(Listing *a, Symbol *fn) {
    size_t begin = fn->value, end = begin + fn->size;
    Decoder d = {0};
    d.a = a;
    d.begin = begin;
    d.end = end;
    d.marks = alloc(end - begin);
    /* First validate boundaries and record targets. This keeps the text
       readable even when GAS chooses a shorter encoding for a branch. */
    int fi = a->fi;
    for (int pass = 0; pass < 2; pass++) {
        d.out = pass ? &a->out : NULL;
        d.pos = begin;
        d.ri = a->ri;
        fi = a->fi;
        AsmFragment *frag = fragment_at(a, fi);
        Cfi *cfi = NULL;
        if (pass && opt.unwind)
            cfi = cfi_begin(d.out, a->section->buf.data + begin, end - begin, fn);
        while (d.pos < end) {
            size_t index = d.pos - begin;
            if (pass) targets(a, d.pos);
            if (pass && (d.marks[index] & 2))
                local_label(&d, (long)d.pos, true);
            d.marks[index] |= 1;
            /* The placeholder is a complete instruction and can itself
               be a branch target. Its replacement may have any length. */
            if (frag && frag->offset <= d.pos) {
                if (frag->offset != d.pos || next_byte(&d) != 0x90) return false;
                if (pass) verbatim(d.out, frag->text);
                frag = fragment_at(a, ++fi);
            } else if (!instruction(&d) || d.bad) {
                return false;
            }
            if (cfi) cfi_step(cfi, d.pos - begin);
            Reloc *r = reloc_at(a, d.ri);
            if (r && r->offset < d.pos) return false;
        }
        if (cfi) cfi_end(cfi);
        if (frag && frag->offset < end) return false;
        if (!pass) {
            for (size_t i = 0; i < end - begin; i++)
                if (d.marks[i] == 2) return false;
        }
    }
    a->fi = fi;
    a->ri = d.ri;
    return true;
}

static void symbol_attrs(Listing *a, Symbol *s) {
    const char *name = a->names[s->index];
    /* GNU as makes a genuinely external reference global automatically.
       An unadorned prototype may instead name a local file-asm label. */
    bool prototype = s->sec == SEC_UNDEF && !s->alias && s->kind == SYM_FUNC;
    if (!s->local && (!prototype || s->weak))
        prints(&a->out, "\t.%s %s\n", s->weak ? "weak" : "globl", name);
    if (s->visibility == VIS_HIDDEN)
        prints(&a->out, "\t.hidden %s\n", name);
    else if (s->visibility == VIS_INTERNAL)
        prints(&a->out, "\t.internal %s\n", name);
    else if (s->visibility == VIS_PROTECTED)
        prints(&a->out, "\t.protected %s\n", name);
    /* A C prototype may refer to an assembly entry point intentionally
       defined as STT_NOTYPE. Giving an undefined reference STT_FUNC
       would override that definition when GNU ld combines objects. */
    if (prototype)
        return;
    if (s->kind == SYM_OBJECT || s->kind == SYM_FUNC || s->kind == SYM_TLS)
        prints(&a->out, "\t.type %s, @%s\n", name, s->kind == SYM_FUNC ? "function" :
               s->kind == SYM_TLS ? "tls_object" : "object");
    if (s->alias)
        prints(&a->out, "\t.set %s, %s\n", name, quoted_name(s->alias));
    else if (s->sec == SEC_COMMON)
        prints(&a->out, "\t.comm %s, %zu, %zu\n", name, s->size, s->value);
    else if (s->sec == SEC_ABS)
        prints(&a->out, "\t.set %s, %zu\n", name, s->value);
}

static void push_section(Buf *out, Symbol *sym) {
    const char *name = sym->section_name;
    /* A GNU section attribute can provide the complete assembler argument,
       including flags, type, entry size and a trailing comment. */
    if (strchr(name, ',')) {
        prints(out, "\t.pushsection %s\n", name);
        return;
    }
    int flags;
    int type = named_type(sym, &flags);
    const char *attrs = flags & SHF_EXECINSTR ? "ax" : flags & SHF_TLS ? "awT" :
                        flags & SHF_WRITE ? "aw" : "a";
    const char *kind = type == SHT_NOBITS ? "nobits" : type == SHT_NOTE ? "note" :
                       type == SHT_INIT_ARRAY ? "init_array" :
                       type == SHT_FINI_ARRAY ? "fini_array" :
                       type == SHT_PREINIT_ARRAY ? "preinit_array" : "progbits";
    prints(out, "\t.pushsection %s,\"%s\",@%s\n", quoted_name(name), attrs, kind);
}

static size_t alignment(Section *s, Symbol *sym) {
    if (sym->kind == SYM_FUNC && sym->alignment < 16) return 16;
    if (sym->alignment && sym->size) return sym->alignment;
    size_t n = s->align;
    while (n > 1 && (sym->value & (n - 1))) n /= 2;
    return n;
}

static void contents(Listing *a, int sec, size_t pos, size_t end) {
    if (sec == SEC_TEXT) {
        while (a->ti < a->targets.len) {
            Symbol *target = a->targets.data[a->ti];
            /* The next function may start exactly at end and have its
               own alignment or a different output section. */
            if (target->value >= end) break;
            if (target->value < pos)
                fatal("misplaced label '%s' in assembly output", target->name);
            if (target->value > pos) data(a, pos, target->value);
            pos = target->value;
            targets(a, pos);
        }
    }
    if (pos == end) return;
    if (nobits(sec))
        prints(&a->out, "\t.zero %zu\n", end - pos);
    else
        data(a, pos, end);
}

static void function_body(Listing *a, Symbol *fn) {
    size_t end = fn->value + fn->size;
    if (!function(a, fn)) {
        AsmFragment *frag = fragment_at(a, a->fi);
        if (frag && frag->offset < end)
            fatal("cannot place inline assembly in '%s' at .text+%zu", fn->name, frag->offset);
        if (opt.unwind)
            fatal("cannot describe unwinding for '%s'", fn->name);
        contents(a, SEC_TEXT, fn->value, end);
    }
    const char *name = a->names[fn->index];
    prints(&a->out, "\t.size %s, .-%s\n\n", name, name);
}

/* A section attribute moves one definition out of its ordinary section.
   The gaps in the native buffer were alignment padding for the old layout.
   Emit alignments at the new locations instead of moving those gaps. */
static void named_sections(Listing *a, int sec, Vec *labels) {
    Section *s = a->section;
    for (int i = 0; i < labels->len; i++) {
        Symbol *sym = labels->data[i];
        if (sym->value > s->buf.len || sym->size > s->buf.len - sym->value)
            fatal("symbol '%s' outside its section in assembly output", sym->name);
        if (sym->section_name)
            push_section(&a->out, sym);
        size_t align = alignment(s, sym);
        if (align > 1 || sym->section_name)
            prints(&a->out, "\t.balign %zu\n", align);
        symbol_attrs(a, sym);
        const char *name = a->names[sym->index];
        prints(&a->out, "%s:\n", name);
        if (sec == SEC_TEXT && sym->kind == SYM_FUNC) {
            if (a->split_text)
                prints(&a->out, "%s%zu.entry:\n", a->branch_prefix, sym->value);
            function_body(a, sym);
        } else {
            contents(a, sec, sym->value, sym->value + sym->size);
            prints(&a->out, "\t.size %s, %zu\n", name, sym->size);
        }
        if (sym->section_name)
            prints(&a->out, "\t.popsection\n");
    }
    if (a->ri != s->relocs.len)
        fatal("relocation outside a named section in assembly output");
}

static void section(Listing *a, int sec, Vec *labels) {
    static const char *const directives[] = {
        "", ".text", ".section .rodata", ".data", ".bss",
        ".section .init_array,\"aw\",@init_array",
        ".section .fini_array,\"aw\",@fini_array",
        ".section .tdata,\"awT\",@progbits",
        ".section .tbss,\"awT\",@nobits",
        ".section .debug_info,\"\",@progbits",
        ".section .debug_abbrev,\"\",@progbits",
        ".section .debug_line,\"\",@progbits"
    };
    _Static_assert(COUNT(directives) == SEC_COUNT, "missing assembler section name");
    Section *s = a->section;
    if (labels->len > 1)
        qsort(labels->data, (size_t)labels->len, sizeof(void *), by_address);
    if (s->relocs.len > 1)
        qsort(s->relocs.data, (size_t)s->relocs.len, sizeof(void *), by_offset);
    prints(&a->out, "\n\t%s\n", directives[sec]);
    for (int j = 0; j < labels->len; j++) {
        Symbol *sym = labels->data[j];
        if (sym->section_name) {
            if (sec == SEC_TEXT && a->exact)
                a->split_text = true;
            named_sections(a, sec, labels);
            return;
        }
    }
    if (s->align > 1)
        prints(&a->out, "\t.balign %zu\n", s->align);
    size_t pos = 0;
    int i = 0;
    while (pos < s->buf.len || i < labels->len) {
        Symbol *fn = NULL;
        while (i < labels->len) {
            Symbol *sym = labels->data[i];
            if (sym->value != pos) break;
            i++;
            const char *name = a->names[sym->index];
            if (sec == SEC_TEXT && sym->kind == SYM_FUNC && !fn)
                fn = sym;
            symbol_attrs(a, sym);
            if (sym != fn && sym->size)
                prints(&a->out, "\t.size %s, %zu\n", name, sym->size);
            prints(&a->out, "%s:\n", name);
        }
        size_t end = i < labels->len ? ((Symbol *)labels->data[i])->value : s->buf.len;
        if (end > s->buf.len || end < pos)
            fatal("symbol outside its section in assembly output");
        if (fn && fn->size <= end - pos) {
            function_body(a, fn);
            pos += fn->size;
        } else if (fn) {
            prints(&a->out, "\t.size %s, %zu\n", a->names[fn->index], fn->size);
        }
        /* GAS can shorten branches and frame-size immediates. Realign
           following functions symbolically instead of retaining the
           encoder's original number of padding bytes. */
        if (sec == SEC_TEXT && !a->exact && i < labels->len) {
            Symbol *next = labels->data[i];
            size_t align = s->align;
            while (align > 1 && (end & (align - 1))) align /= 2;
            Reloc *r = reloc_at(a, a->ri);
            if (next->kind == SYM_FUNC && align > 1 && end - pos < align &&
                (!r || r->offset >= end)) {
                size_t j = pos;
                while (j < end && (s->buf.data[j] == 0 || s->buf.data[j] == 0x90)) j++;
                if (j == end) {
                    prints(&a->out, "\t.balign %zu\n", align);
                    pos = end;
                }
            }
        }
        contents(a, sec, pos, end);
        pos = end;
    }
}

void write_asm(Object *obj, const char *path) {
    auto_sections(obj);
    Listing a = {0};
    Vec labels[SEC_COUNT] = {0};
    Map seen = {0};
    a.names = ARRAY(const char *, obj->symbols.len);
    a.exact = obj->sec[SEC_DINFO].buf.len || obj->sec[SEC_DLINE].buf.len;
    a.fragments = &obj->fragments;
    if (a.exact && (obj->file_asm.len || obj->fragments.len))
        fatal("-g -S cannot preserve source addresses with inline assembly (use -g0)");
    a.branch_prefix = ".Lhaya.j.";
    /* Keep a local STT_FILE even for a fully conditional translation
       unit. GNU as can otherwise omit .symtab, which objtool needs. */
    const char *slash = strrchr(obj->path, '/');
    prints(&a.out, "\t.file %s\n", quote_filename(slash ? slash + 1 : obj->path));
    if (ilp32())
        prints(&a.out, "\t.%s\n", opt.x86_bits == 16 ? "code16gcc" : "code32");
    for (int i = 0; i < obj->file_asm.len; i++) {
        avoid_labels(&a, obj->file_asm.data[i]);
        verbatim(&a.out, obj->file_asm.data[i]);
    }
    for (int i = 0; i < obj->fragments.len; i++)
        avoid_labels(&a, fragment_at(&a, i)->text);
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        s->index = i;
        avoid_labels(&a, s->name);
        if (!s->local)
            map_set(&seen, s->name, s);
    }
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (s->sec == SEC_UNDEF && !s->referenced && !s->alias) continue;
        a.names[i] = asm_name(&seen, s);
        /* The i386 emitter has already written complete functions, including
           the named entry and local label symbols used in C initializers. */
        if (ilp32() && s->sec == SEC_ABS && (s->kind == SYM_FUNC || s->kind == SYM_NOTYPE))
            continue;
        if (s->sec == SEC_TEXT && s->kind == SYM_NOTYPE && s->local && !s->alias)
            push(&a.targets, s);
        else if (!s->alias && s->sec > SEC_UNDEF && s->sec < SEC_COUNT)
            push(&labels[s->sec], s);
        else
            symbol_attrs(&a, s);
    }
    if (a.targets.len > 1)
        qsort(a.targets.data, (size_t)a.targets.len, sizeof(void *), by_address);
    for (int sec = SEC_TEXT; sec < SEC_COUNT; sec++) {
        a.section = &obj->sec[sec];
        a.ri = 0;
        if (a.section->buf.len || labels[sec].len)
            section(&a, sec, &labels[sec]);
    }
    if (a.fi != obj->fragments.len)
        fatal("inline assembly placeholder outside a function");
    if (a.ti != a.targets.len)
        fatal("label outside the text section");
    prints(&a.out, "\n\t.section .note.GNU-stack,\"\",@progbits\n");
    write_file(path, a.out.data, a.out.len, false);
}
