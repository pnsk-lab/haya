/* Assemble AT&T templates after GNU constraint substitution. A register,
   mnemonic or unambiguous opcode must supply every operand width. */
#include "x64.h"

enum { NONE, GP, XMM, MEM, IMM };

typedef struct {
    int kind, width, reg, index, scale;
    int64_t value; /* immediate, displacement or symbol addend */
    Symbol *sym;
} Arg;

typedef struct {
    CG *g;
    Token *tok;
    const char *line, *p;
    bool lock;
} Input;

static _Noreturn void invalid(Input *in) {
    error_tok(in->tok, "unsupported or malformed asm '%.*s' requires -S and a GNU assembler",
              120, in->line);
}

static void spaces(Input *in) {
    in->p += strspn(in->p, " \r\t");
}

static bool eat(Input *in, char c) {
    if (*in->p != c) return false;
    in->p++;
    spaces(in);
    return true;
}

static const char *word(Input *in) {
    const char *p = in->p;
    size_t n = strspn(p, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_.$0123456789");
    if (!n) invalid(in);
    in->p += n;
    spaces(in);
    return copystr(p, n);
}

static bool digit(char c) {
    return c >= '0' && c <= '9';
}

static int64_t number(Input *in) {
    const char *p = in->p;
    bool negative = *p == '-';
    if (negative || *p == '+') p++;
    if (!digit(*p)) invalid(in);
    errno = 0;
    char *end;
    uint64_t n = strtoull(p, &end, 0);
    if (errno || end == p || (negative && n > (1ULL << 63))) invalid(in);
    if (negative) n = 0 - n;
    in->p = end;
    spaces(in);
    return (int64_t)n;
}

static Arg reg_operand(Input *in) {
    Arg a = {.kind = GP};
    const char *s = word(in);
    if (!strncmp(s, "xmm", 3) && digit(s[3])) {
        int reg = s[3] - '0';
        if (s[4]) {
            if (reg != 1 || !digit(s[4]) || s[4] > '5' || s[5]) invalid(in);
            reg = reg * 10 + s[4] - '0';
        }
        a.kind = XMM;
        a.reg = reg;
    } else {
        a.reg = asm_gpr(s, &a.width);
        /* Require -S for AH..BH. These legacy registers cannot be
           selected together with operands requiring a REX prefix. */
        if (a.reg < 0) invalid(in);
    }
    return a;
}

/* A substituted RIP-relative operand can denote a block-local static.
   Require a unique, known symbol to preserve its original linkage. */
static Symbol *lookup(Input *in, const char *name) {
    Vec *symbols = &in->g->obj->symbols;
    Symbol *found = NULL;
    for (int i = 0; i < symbols->len; i++) {
        Symbol *sym = symbols->data[i];
        if (!strcmp(sym->name, name)) {
            if (found || sym->kind == SYM_TLS) invalid(in);
            found = sym;
        }
    }
    if (!found) invalid(in);
    found->asm_referenced = true;
    return found;
}

static Arg operand(Input *in) {
    if (eat(in, '%')) return reg_operand(in);
    if (eat(in, '$')) return (Arg){.kind = IMM, .value = number(in)};
    Arg a = {.kind = MEM, .index = -1};
    if (*in->p != '(' && *in->p != '+' && *in->p != '-' && !digit(*in->p))
        a.sym = lookup(in, word(in));
    if (*in->p != '(') {
        if (a.sym && *in->p != '+' && *in->p != '-') invalid(in);
        a.value = number(in);
        if (a.value != (int32_t)a.value) invalid(in);
    }
    if (!eat(in, '(') || !eat(in, '%')) invalid(in);
    if (!strncmp(in->p, "rip", 3)) {
        in->p += 3;
        spaces(in);
        a.reg = RIP;
    } else {
        Arg base = reg_operand(in);
        if (base.width != 8 || a.sym) invalid(in);
        a.reg = base.reg;
        if (eat(in, ',')) {
            if (!eat(in, '%')) invalid(in);
            Arg index = reg_operand(in);
            if (index.width != 8 || index.reg == RSP) invalid(in);
            a.index = index.reg;
            if (eat(in, ',')) {
                int64_t scale = number(in);
                if (scale != 1 && scale != 2 && scale != 4 && scale != 8) invalid(in);
                a.scale = scale == 1 ? 0 : scale == 2 ? 1 : scale == 4 ? 2 : 3;
            }
        }
    }
    if (!eat(in, ')')) invalid(in);
    return a;
}

/* A RIP displacement is relative to the end of the instruction,
   including any immediate following the displacement. */
static void encode(Input *in, int opcode, int width, int reg, Arg arg, int tail) {
    CG *g = in->g;
    if (width == 2) emit(g, 0x66);
    if (in->lock) emit(g, 0xf0);
    if (arg.kind != MEM) {
        rr(g, opcode, width == 8, reg, arg.reg);
    } else if (arg.index >= 0) {
        sib(g, opcode, width == 8, reg, arg.reg, arg.index, arg.scale, (int)arg.value);
    } else {
        rm(g, opcode, width == 8, reg, arg.reg, arg.sym ? 0 : (int)arg.value);
        if (arg.sym)
            relocate(g->obj, SEC_TEXT, g->code->len - 4, REL_PC32,
                     arg.sym, arg.value - 4 - tail);
    }
}

static int suffix(char c) {
    return c == 'b' ? 1 : c == 'w' ? 2 : c == 'l' ? 4 : c == 'q' ? 8 : 0;
}

static int width_of(Input *in, int suffix_width, Arg a, Arg b) {
    int size = suffix_width ? suffix_width : b.width ? b.width : a.width;
    if (!size || (a.width && a.width != size) || (b.width && b.width != size))
        invalid(in);
    return size;
}

static bool plain(const char *name, int prefix, CG *g) {
    static const struct {
        const char *name;
        unsigned char len, code[4];
    } simple[] = {
        {"nop", 1, {0x90}}, {"pause", 2, {0xf3,0x90}},
        {"mfence", 3, {0x0f,0xae,0xf0}}, {"lfence", 3, {0x0f,0xae,0xe8}},
        {"sfence", 3, {0x0f,0xae,0xf8}}, {"rdtsc", 2, {0x0f,0x31}},
        {"rdtscp", 3, {0x0f,0x01,0xf9}}, {"cpuid", 2, {0x0f,0xa2}},
        {"ud2", 2, {0x0f,0x0b}}, {"int3", 1, {0xcc}},
        {"endbr64", 4, {0xf3,0x0f,0x1e,0xfa}},
        {"cld", 1, {0xfc}}, {"std", 1, {0xfd}}, {"clc", 1, {0xf8}},
        {"stc", 1, {0xf9}}, {"cmc", 1, {0xf5}}, {"syscall", 2, {0x0f,0x05}},
        {"ret", 1, {0xc3}}, {"retq", 1, {0xc3}}, {"leave", 1, {0xc9}},
        {"movsb", 1, {0xa4}}, {"movsl", 1, {0xa5}}, {"movsq", 2, {0x48,0xa5}},
        {"stosb", 1, {0xaa}}, {"stosl", 1, {0xab}}, {"stosq", 2, {0x48,0xab}},
        {"cmpsb", 1, {0xa6}}, {"scasb", 1, {0xae}}
    };
    if (prefix == 0xf0) return false;
    for (size_t i = 0; i < COUNT(simple); i++) {
        if (strcmp(simple[i].name, name)) continue;
        if (prefix && strcmp(name, "nop") && strncmp(name, "movs", 4) &&
            strncmp(name, "stos", 4) && strcmp(name, "cmpsb") && strcmp(name, "scasb"))
            return false;
        if (prefix == 0xf2 && strcmp(name, "cmpsb") && strcmp(name, "scasb"))
            return false;
        append(g->code, simple[i].code, simple[i].len);
        return true;
    }
    return false;
}

/* Convert to the operand's bit pattern before testing for the short
   sign-extended immediate encoding. Accept both $-1 and $0xffffffff for l. */
static int64_t immediate(Input *in, int size, int64_t n) {
    if (size == 1 && n >= INT8_MIN && n <= UINT8_MAX) return (int8_t)n;
    if (size == 2 && n >= INT16_MIN && n <= UINT16_MAX) return (int16_t)n;
    if (size == 4 && n >= INT32_MIN && n <= UINT32_MAX) return (int32_t)n;
    if (size == 8 && n == (int32_t)n) return n;
    invalid(in);
}

static void literal(CG *g, int bytes, int64_t n) {
    append(g->code, &n, bytes);
}

enum { ALU, MOV, MOVABS, TEST, RMW, LEA, BIT, UNARY, SHIFT, IMUL, READ, BSWAP };

typedef struct {
    const char *name;
    int form, code;
} Op;

static const Op ops[] = {
    {"add", ALU, X_ADD}, {"or", ALU, X_OR}, {"adc", ALU, X_ADC},
    {"sbb", ALU, X_SBB}, {"and", ALU, X_AND}, {"sub", ALU, X_SUB},
    {"xor", ALU, X_XOR}, {"cmp", ALU, X_CMP},
    {"mov", MOV, 0}, {"movabs", MOVABS, 0}, {"test", TEST, 0},
    {"xchg", RMW, 0x86}, {"xadd", RMW, 0x0fc0}, {"cmpxchg", RMW, 0x0fb0},
    {"lea", LEA, 0x8d}, {"bswap", BSWAP, 0},
    {"bt", BIT, 4}, {"bts", BIT, 5}, {"btr", BIT, 6}, {"btc", BIT, 7},
    {"inc", UNARY, 0}, {"dec", UNARY, 1}, {"not", UNARY, 2}, {"neg", UNARY, 3},
    {"mul", UNARY, 4}, {"imul", IMUL, 5}, {"div", UNARY, 6}, {"idiv", UNARY, 7},
    {"rol", SHIFT, X_ROL}, {"ror", SHIFT, X_ROR}, {"rcl", SHIFT, 2}, {"rcr", SHIFT, 3},
    {"shl", SHIFT, X_SHL}, {"sal", SHIFT, X_SHL}, {"shr", SHIFT, X_SHR},
    {"sar", SHIFT, X_SAR}, {"bsf", READ, 0x0fbc}, {"bsr", READ, 0x0fbd}
};

static void with_immediate(Input *in, const Op *op, int size, int64_t n, Arg b) {
    CG *g = in->g;
    bool byte_op = size == 1;
    int bytes = size == 8 ? 4 : size;
    if ((op->form == MOVABS || op->form == MOV) && b.kind == GP) {
        bool full = size == 8 && (op->form == MOVABS || n != (int32_t)n);
        if (size == 8 && !full) {
            encode(in, 0xc7, size, 0, b, 4);
        } else {
            if (size == 2) emit(g, 0x66);
            if (full || b.reg >= 8 || (byte_op && b.reg >= 4))
                emit(g, (full ? 0x48 : 0x40) | (b.reg >> 3));
            emit(g, (byte_op ? 0xb0 : 0xb8) + (b.reg & 7));
        }
        literal(g, full ? 8 : bytes, full ? n : immediate(in, size, n));
        return;
    }
    n = immediate(in, size, n);
    bool small = !byte_op && n == (int8_t)n;
    if (op->form == MOV) {
        encode(in, byte_op ? 0xc6 : 0xc7, size, 0, b, bytes);
    } else if (b.kind == GP && b.reg == RAX && (!small || op->form == TEST)) {
        if (size == 8) emit(g, 0x48);
        if (size == 2) emit(g, 0x66);
        emit(g, (op->form == TEST ? 0xa8 : op->code * 8 + 4) + !byte_op);
    } else if (op->form == TEST) {
        encode(in, byte_op ? 0xf6 : 0xf7, size, 0, b, bytes);
    } else {
        if (small) bytes = 1;
        encode(in, byte_op ? 0x80 : small ? 0x83 : 0x81, size, op->code, b, bytes);
    }
    literal(g, bytes, n);
}

static bool allowed_lock(const Op *op) {
    return (op->form == ALU && op->code != X_CMP) || op->form == RMW ||
           (op->form == BIT && op->code != 4) || (op->form == UNARY && op->code <= 3);
}

static void integer_op(Input *in, const Op *op, int size, Arg a, Arg b) {
    CG *g = in->g;
    int code = op->code;
    if (in->lock && (!allowed_lock(op) || (b.kind ? b.kind : a.kind) != MEM)) invalid(in);
    if (op->form == SHIFT && !b.kind) {
        b = a;
        a = (Arg){.kind = IMM, .value = 1};
    }
    if (!b.kind) {
        size = width_of(in, size, a, b);
        if (op->form == BSWAP) {
            if (size < 4 || a.kind != GP) invalid(in);
            if (size == 8 || a.reg >= 8)
                emit(g, (size == 8 ? 0x48 : 0x40) | (a.reg >> 3));
            emit(g, 0x0f);
            emit(g, 0xc8 + (a.reg & 7));
        } else {
            if ((op->form != UNARY && op->form != IMUL) || a.kind == IMM) invalid(in);
            encode(in, (code < 2 ? 0xfe : 0xf6) + (size != 1), size, code, a, 0);
        }
        return;
    }
    if (b.kind == IMM || (a.kind == MEM && b.kind == MEM)) invalid(in);
    if (op->form == SHIFT) {
        size = width_of(in, size, b, (Arg){0});
        if (a.kind == GP && a.reg == RCX && a.width == 1) {
            encode(in, size == 1 ? 0xd2 : 0xd3, size, code, b, 0);
        } else {
            if (a.kind != IMM) invalid(in);
            int count = (uint8_t)immediate(in, 1, a.value);
            if (count == 1) encode(in, size == 1 ? 0xd0 : 0xd1, size, code, b, 0);
            else {
                encode(in, size == 1 ? 0xc0 : 0xc1, size, code, b, 1);
                emit(g, count);
            }
        }
        return;
    }
    size = width_of(in, size, a, b);
    switch (op->form) {
    case ALU: case TEST: case MOV: case MOVABS:
        if (op->form == MOVABS && (size != 8 || a.kind != IMM || b.kind != GP))
            invalid(in);
        if (a.kind == IMM) {
            with_immediate(in, op, size, a.value, b);
            return;
        }
        code = op->form == MOV ? 0x88 : op->form == TEST ? 0x84 : 8 * code;
        if (a.kind == MEM) {
            if (op->form == TEST) invalid(in);
            encode(in, code + 2 + (size != 1), size, b.reg, a, 0);
        } else {
            encode(in, code + (size != 1), size, a.reg, b, 0);
        }
        return;
    case RMW:
        if (a.kind != GP) invalid(in);
        if (code == 0x86 && size != 1 && b.kind == GP && (!a.reg || !b.reg)) {
            /* The short form of xchg eax,eax is a NOP, which would
               incorrectly preserve the upper half of RAX. */
            int other = a.reg | b.reg;
            if (other || size != 4) {
                if (size == 2) emit(g, 0x66);
                if (other >= 8 || (other && size == 8))
                    emit(g, (size == 8 ? 0x48 : 0x40) | (other >> 3));
                emit(g, 0x90 + (other & 7));
                return;
            }
        }
        encode(in, code + (size != 1), size, a.reg, b, 0);
        return;
    case BIT:
        if (size == 1) invalid(in);
        if (a.kind == IMM) {
            encode(in, 0x0fba, size, code, b, 1);
            emit(g, immediate(in, 1, a.value));
        } else {
            if (a.kind != GP) invalid(in);
            encode(in, 0x0fa3 + 8 * (code - 4), size, a.reg, b, 0);
        }
        return;
    case LEA: case IMUL: case READ:
        if (size == 1 || b.kind != GP || a.kind == IMM ||
            (op->form == LEA && a.kind != MEM)) invalid(in);
        encode(in, op->form == IMUL ? 0x0faf : code, size, b.reg, a, 0);
        return;
    default: invalid(in);
    }
}

/* SSE/SSE2 source may be memory, destination must be XMM except on stores. */
static bool simd(Input *in, const char *name, Arg a, Arg b) {
    static const struct {
        const char *name;
        int opcode;
    } arithmetic[] = {
        {"mov", 0x10}, {"add", 0x58}, {"sub", 0x5c}, {"mul", 0x59},
        {"div", 0x5e}, {"sqrt", 0x51}, {"min", 0x5d}, {"max", 0x5f},
        {"xor", 0x57}, {"and", 0x54}, {"or", 0x56}, {"andn", 0x55}
    };
    size_t n = strlen(name);
    if (n < 4) return false;
    const char *tail = name + n - 2;
    int prefix = !strcmp(tail, "ss") ? 0xf3 : !strcmp(tail, "sd") ? 0xf2 :
                 !strcmp(tail, "pd") ? 0x66 : !strcmp(tail, "ps") ? 0 : -1;
    if (prefix < 0) return false;
    for (size_t i = 0; i < COUNT(arithmetic); i++) {
        const char *base = arithmetic[i].name;
        if (strlen(base) != n - 2 || strncmp(base, name, n - 2)) continue;
        int op = arithmetic[i].opcode;
        if (op == 0x10 && tail[0] == 'p') invalid(in); /* movps/movpd are not mnemonics */
        if (op >= 0x54 && op <= 0x57 && tail[0] != 'p') invalid(in);
        if (prefix) emit(in->g, prefix);
        if (op == 0x10 && b.kind == MEM && a.kind == XMM)
            encode(in, 0x0f11, 0, a.reg, b, 0);
        else if (b.kind == XMM && (a.kind == XMM || a.kind == MEM))
            encode(in, 0x0f00 + op, 0, b.reg, a, 0);
        else
            invalid(in);
        return true;
    }
    return false;
}

static void instruction(Input *in, const char *name, int prefix, Arg a, Arg b) {
    size_t n = strlen(name);
    in->lock = prefix == 0xf0;
    if (prefix && !in->lock) invalid(in);
    if (!prefix && (!strcmp(name, "push") || !strcmp(name, "pushq") ||
                    !strcmp(name, "pop") || !strcmp(name, "popq"))) {
        if (a.kind != GP || a.width != 8 || b.kind) invalid(in);
        if (a.reg >= 8) emit(in->g, 0x41);
        emit(in->g, (name[1] == 'u' ? 0x50 : 0x58) + (a.reg & 7));
        return;
    }
    if (a.kind == XMM || b.kind == XMM) {
        if (!prefix && simd(in, name, a, b)) return;
        invalid(in);
    }
    int size = suffix(name[n - 1]);
    if (!prefix && n == 6 && (!strncmp(name, "movz", 4) || !strncmp(name, "movs", 4))) {
        int from = suffix(name[4]);
        bool sign = name[3] == 's';
        if (!from || size <= from || (!sign && from == 4) || b.kind != GP ||
            b.width != size || (a.kind != MEM && (a.kind != GP || a.width != from)))
            invalid(in);
        int op = from == 4 ? 0x63 : (sign ? 0x0fbe : 0x0fb6) + from - 1;
        encode(in, op, size, b.reg, a, 0);
        return;
    }
    if (!prefix && !strncmp(name, "set", 3)) {
        int cc = asm_condition(name + 3, n - 3);
        if (cc < 0 || b.kind || (a.kind != MEM && (a.kind != GP || a.width != 1))) invalid(in);
        encode(in, 0x0f90 + cc, 1, 0, a, 0);
        return;
    }
    if (!prefix && !strncmp(name, "cmov", 4)) {
        int cc = asm_condition(name + 4, n - 4);
        if (cc >= 0) size = 0;
        else if (size) cc = asm_condition(name + 4, n - 5);
        if (cc < 0 || a.kind == IMM || b.kind != GP) invalid(in);
        size = width_of(in, size, a, b);
        if (size == 1) invalid(in);
        encode(in, 0x0f40 + cc, size, b.reg, a, 0);
        return;
    }
    for (size_t i = 0; i < COUNT(ops); i++) {
        size_t len = strlen(ops[i].name);
        if ((n == len || (size && n == len + 1)) && !memcmp(name, ops[i].name, len)) {
            integer_op(in, &ops[i], n == len ? 0 : size, a, b);
            return;
        }
    }
    invalid(in);
}

/* The only branch targets accepted here are the exact placeholders
   generated for this asm goto. Haya's branch graph handles relaxation. */
static void branch(Input *in, const char *name, int unique, Jump *labels, int count) {
    const char *target = word(in);
    bool always = !strcmp(name, "jmp");
    int cc = asm_condition(name + 1, strlen(name + 1));
    if ((!always && cc < 0) || *in->p) invalid(in);
    const char *prefix = format(".Lhaya.ag.%d.", unique);
    size_t n = strlen(prefix);
    if (strncmp(target, prefix, n) || !digit(target[n])) invalid(in);
    const char *p = target + n;
    if (p[0] == '0' && p[1]) invalid(in);
    char *end;
    unsigned long i = strtoul(p, &end, 10);
    if (*end || i >= (unsigned)count) invalid(in);
    if (always) jmp(in->g, &labels[i]);
    else jcc(in->g, cc, &labels[i]);
}

void native_asm(CG *g, Token *tok, const char *text, int unique, Jump *labels, int nlabels) {
    Input in = {.g = g, .tok = tok, .line = text};
    int prefix = 0;
    while (*text) {
        size_t len = strcspn(text, "#;\n");
        in.p = in.line = copystr(text, len);
        text += len;
        if (*text == '#') text += strcspn(text, "\n");
        if (*text) text++;
        spaces(&in);
        if (!*in.p) continue;

        const char *name = word(&in);
        int pre = !strcmp(name, "lock") ? 0xf0 :
                  !strcmp(name, "rep") || !strcmp(name, "repe") || !strcmp(name, "repz") ? 0xf3 :
                  !strcmp(name, "repne") || !strcmp(name, "repnz") ? 0xf2 : 0;
        if (pre) {
            if (prefix) invalid(&in);
            prefix = pre;
            if (!*in.p) continue; /* e.g. rep; nop */
            name = word(&in);
        }
        if (!*in.p) {
            if (prefix) emit(g, prefix);
            if (!plain(name, prefix, g)) invalid(&in);
        } else if (!prefix && name[0] == 'j') {
            branch(&in, name, unique, labels, nlabels);
        } else {
            Arg a = operand(&in), b = {0};
            if (eat(&in, ',')) b = operand(&in);
            if (*in.p) invalid(&in);
            instruction(&in, name, prefix, a, b);
        }
        prefix = 0;
    }
    if (prefix) invalid(&in);
}
