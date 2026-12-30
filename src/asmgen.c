/* Extended asm for the x86-64 target. Allocate the simultaneous machine
   operands first, then stage expressions that can clobber one another
   in private frame slots. Plain locals can use their own frame slots.
   All paths, including asm goto edges, perform output writeback. */
#include "parse.h"
#include "x64.h"

enum { REG, MEM, IMM, FLAGS, TIE };
enum { READ = 1, WRITE = 2, SIMD = 16 };
#define BIT(r) (1u << (r))
#define GPRS (0xffffu & ~(BIT(RSP) | BIT(RBP)))
#define XMMS 0xffff0000u

typedef struct {
    Node *expr;
    int kind, size;
    bool output, read, early, matched, fixed_sp, spill;
    unsigned mask;
    int phase;        /* which half of the asm needs this register */
    int reg, tie, cc;
    int addr, value;  /* temporary slots */
    int base;         /* direct memory base, or -1 for an address in reg */
    Constant c;       /* constant input or memory displacement plus symbol */
} Operand;

typedef struct {
    Token *tok;
    InlineAsm *spec;
    int count, label_base, unique;
    unsigned clobbered;
    bool direct_edges;
    bool *high;
    Operand *ops;
} Asm;

static const char *const names[4][16] = {
    {"al","cl","dl","bl","spl","bpl","sil","dil",
     "r8b","r9b","r10b","r11b","r12b","r13b","r14b","r15b"},
    {"ax","cx","dx","bx","sp","bp","si","di",
     "r8w","r9w","r10w","r11w","r12w","r13w","r14w","r15w"},
    {"eax","ecx","edx","ebx","esp","ebp","esi","edi",
     "r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"},
    {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
     "r8","r9","r10","r11","r12","r13","r14","r15"}
};

int asm_gpr(const char *s, int *width) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 16; j++)
            if (!strcmp(s, names[i][j])) {
                *width = 1 << i;
                return j;
            }
    return -1;
}

static int reg_number(const char *s) {
    if (*s == '%') s++;
    int width, reg = asm_gpr(s, &width);
    if (reg >= 0) return reg;
    if ((*s == 'x' || *s == 'y' || *s == 'z') && s[1] == 'm' && s[2] == 'm') {
        char *end;
        unsigned long n = strtoul(s + 3, &end, 10);
        if (s[3] && !*end && n < 16) return SIMD + (int)n;
    }
    if (s[0] && s[1] == 'h' && !s[2]) {
        const char *p = "acdb";
        const char *r = strchr(p, *s);
        if (r) return (int)(r - p);
    }
    return -1;
}

static bool special_clobber(const char *s) {
    if (!strncmp(s, "st(", 3))
        return s[3] >= '0' && s[3] <= '7' && !strcmp(s + 4, ")");
    if (!strncmp(s, "mm", 2))
        return s[2] >= '0' && s[2] <= '7' && !s[3];
    return !strcmp(s, "cc") || !strcmp(s, "memory") ||
        !strcmp(s, "flags") || !strcmp(s, "dirflag") || !strcmp(s, "fpsr") ||
        !strcmp(s, "st");
}

int asm_condition(const char *s, size_t n) {
    static const char *const pairs[][2] = {
        {"o","no"}, {"b","ae"}, {"e","ne"}, {"be","a"},
        {"s","ns"}, {"p","np"}, {"l","ge"}, {"le","g"}
    };
    static const char *const synonyms[][2] = {
        {"",""}, {"c","nc"}, {"z","nz"}, {"na","nbe"},
        {"",""}, {"pe","po"}, {"nge","nl"}, {"ng","nle"}
    };
    if (n == 3 && !memcmp(s, "nae", n)) return CC_B;
    if (n == 2 && !memcmp(s, "nb", n)) return CC_AE;
    for (int i = 0; n && i < 16; i++) {
        const char *a = pairs[i / 2][i & 1], *b = synonyms[i / 2][i & 1];
        if ((strlen(a) == n && !memcmp(a, s, n)) || (strlen(b) == n && !memcmp(b, s, n)))
            return i;
    }
    return -1;
}

static int number(Asm *a, const char **p, bool label) {
    const char *s = *p;
    if (*s == '[') {
        const char *end = strchr(++s, ']');
        if (!end) error_tok(a->tok, "unterminated asm operand name");
        *p = end + 1;
        size_t len = end - s;
        for (int i = 0; i < (label ? a->spec->nlabels : a->count); i++) {
            const char *name = label ? a->spec->labels[i].name : a->spec->operands[i].name;
            if (name && strlen(name) == len && !memcmp(name, s, len)) return i;
        }
        error_tok(a->tok, "unknown asm %s '%.*s'", label ? "label" : "operand", (int)len, s);
    }
    if (*s < '0' || *s > '9')
        error_tok(a->tok, "expected an asm operand number or name");
    int n = 0;
    do {
        if (n > 1000000) error_tok(a->tok, "asm operand number too large");
        n = n * 10 + (*s++ - '0');
    } while (*s >= '0' && *s <= '9');
    *p = s;
    if (label) n -= a->label_base;
    if (n < 0 || n >= (label ? a->spec->nlabels : a->count))
        error_tok(a->tok, "asm %s number out of range", label ? "label" : "operand");
    return n;
}

static int64_t signed_width(int64_t v, int size) {
    if (size == 1) return (int8_t)v;
    if (size == 2) return (int16_t)v;
    if (size == 4) return (int32_t)v;
    return v;
}

/* A direct object reference does not use an address register. Preserve
   the original width of memory operands, including structures and arrays. */
static bool direct_memory(Operand *op) {
    Node *n = op->expr;
    int64_t d = 0;
    while (n->kind == N_MEMBER) {
        if (n->field->bitfield) return false;
        d += n->field->offset;
        n = n->lhs;
    }
    Constant c = {0};
    int base = RIP;
    if (n->kind == N_VAR && !n->var->is_vla && !n->var->reg && !n->var->asm_register) {
        if (n->var->sym) c.sym = n->var->sym;
        else {
            c.i = -n->var->offset;
            base = RBP;
        }
    } else if (n->kind != N_DEREF || !evaluate(n->lhs, &c)) {
        return false;
    }
    if (c.sym && (c.sym->kind == SYM_TLS ||
                  (opt.pic && !direct_symbol(c.sym)))) return false;
    c.i = (int64_t)((uint64_t)c.i + (uint64_t)d);
    if (c.i != (int32_t)c.i) return false;
    op->base = base;
    op->c = c;
    return true;
}

static bool accepts(char c, Constant v) {
    if (v.sym) {
        if (v.sym->kind == SYM_TLS) return false;
        /* A generic constraint can use the normal register path
           when the address must be loaded through the GOT. */
        if (opt.pic && (!direct_symbol(v.sym) || strchr("gpX", c)))
            return false;
        return strchr("iesgpX", c) != NULL;
    }
    int64_t n = v.i;
    switch (c) {
    case 'i': case 'n': case 'p': case 'X': return true;
    case 'g': case 'e': return n == (int32_t)n;
    case 'I': return n >= 0 && n <= 31;
    case 'J': return n >= 0 && n <= 63;
    case 'K': return n == (int8_t)n;
    case 'L': return n == 255 || n == 65535 || n == UINT32_MAX;
    case 'M': return n >= 0 && n <= 3;
    case 'N': return n >= 0 && n <= 255;
    case 'O': return n >= 0 && n <= 127;
    case 'Z': return n == (uint32_t)n;
    default: return false;
    }
}

static unsigned reg_class(char c) {
    switch (c) {
    case 'r': case 'q': case 'g': case 'p': case 'X': return GPRS;
    case 'Q': return 15;
    case 'R': return 255 & GPRS;
    case 'U': return GPRS & ~(BIT(RBX) | BIT(R12) | BIT(R13) | BIT(R14) | BIT(R15));
    case 'a': return BIT(RAX);
    case 'b': return BIT(RBX);
    case 'c': return BIT(RCX);
    case 'd': return BIT(RDX);
    case 'A': return BIT(RAX) | BIT(RDX);
    case 'S': return BIT(RSI);
    case 'D': return BIT(RDI);
    case 'x': case 'v': return XMMS;
    default: return 0;
    }
}

static bool use_memory(Operand *op) {
    if (!lvalue(op->expr)) return false;
    op->kind = MEM;
    op->spill = false;
    op->phase = READ;
    op->c = (Constant){0};
    op->mask = direct_memory(op) ? 0 : GPRS;
    return true;
}

/* Select one comma-separated alternative for all operands together. */
static bool constrain(Asm *a, int i, int alt) {
    Operand *op = a->ops + i;
    AsmOperand *arg = a->spec->operands + i;
    Node *n = op->expr = arg->expr;
    Type *ty = n->ty;
    op->size = ty->size <= INT32_MAX ? (int)ty->size : 0;
    op->output = i < a->spec->outputs;
    op->read = !op->output || strchr(arg->constraint, '+');
    op->reg = op->base = -1;
    const char *p = arg->constraint;
    while (alt-- > 0) p = strchr(p, ',') + 1;
    const char *end = strchr(p, ',');
    if (!end) end = p + strlen(p);
    bool constant = !op->output && !int128(ty) && (integer(ty) || ty->kind == TY_PTR ||
                      ty->kind == TY_ARRAY || ty->kind == TY_FUNC) && evaluate(n, &op->c);
    if (constant && !op->c.sym)
        op->c.i = signed_width(op->c.i, op->size);
    bool immediate = false, mem = false;
    int fixed = -1;
    if (n->kind == N_VAR && n->var->asm_register) {
        fixed = reg_number(n->var->asm_register);
        if (fixed < 0)
            error_tok(n->tok, "unknown register '%s'", n->var->asm_register);
    }
    while (p < end) {
        char c = *p++;
        if (c == '#') break;
        if (c == '&') op->early = true;
        else if (strchr("=+%?!*^$ \t", c)) continue;
        else if (c == '@' && op->output && end - p >= 3 && !memcmp(p, "cc", 2)) {
            op->kind = FLAGS;
            op->cc = asm_condition(p + 2, end - p - 2);
            return op->cc >= 0 && integer(ty) && !op->read && op->size <= 8;
        } else if (c == '[' || (c >= '0' && c <= '9')) {
            p--;
            int tie = number(a, &p, false);
            if (op->output || tie >= a->spec->outputs || p != end) return false;
            if (op->size != 1 && op->size != 2 && op->size != 4 && op->size != 8)
                return false;
            Operand *out = a->ops + tie;
            if (out->kind != REG || out->read || out->matched) return false;
            if (op->size < 4) out->mask &= ~XMMS;
            if (fixed >= 0) out->mask &= BIT(fixed);
            if (a->high[i]) out->mask &= 15;
            if (!out->mask) return false;
            out->matched = true;
            out->phase = READ | WRITE;
            op->kind = TIE;
            op->tie = tie;
            return true;
        } else if (c == 'Y' && p < end && *p == 'z') {
            op->mask |= BIT(SIMD);
            p++;
        } else {
            if (!reg_class(c) && !strchr("moVinesIJKLMNOZ", c)) return false;
            op->mask |= reg_class(c);
            if (strchr("moVgX", c)) mem = true;
            if (constant && accepts(c, op->c)) immediate = true;
        }
    }
    if (immediate && fixed < 0) {
        op->kind = IMM;
        return true;
    }
    if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC) {
        if (op->output) op->mask = 0;
        else op->size = 8;
    }
    if (op->size != 1 && op->size != 2 && op->size != 4 && op->size != 8)
        op->mask = 0;
    if (op->size < 4 || opt.no_simd) op->mask &= ~XMMS;
    if (a->high[i]) op->mask &= 15;
    if (fixed == RSP || fixed == RBP) {
        if ((op->mask & GPRS) != GPRS) return false;
        op->kind = REG;
        op->reg = fixed;
        op->fixed_sp = true;
        op->mask = 0;
        return true;
    }
    if (fixed >= 0) op->mask &= BIT(fixed);
    op->mask &= ~a->clobbered;
    if (op->mask) {
        /* GNU code sometimes names a read-write register variable again
           as an input. Both spellings denote the same incoming value. */
        if (fixed >= 0 && !op->output && !ty->is_volatile && !ty->is_atomic) {
            for (int j = 0; j < i; j++) {
                Operand *src = a->ops + j;
                if (src->kind == REG && src->read && src->mask == op->mask &&
                    src->expr->kind == N_VAR && src->expr->var == n->var) {
                    op->kind = TIE;
                    op->tie = j;
                    op->mask = 0;
                    op->read = false;
                    return true;
                }
            }
        }
        op->spill = mem && fixed < 0;
        op->phase = op->output ? WRITE : READ;
        if (op->output && (op->read || op->early)) op->phase |= READ;
        return true;
    }
    return mem && fixed < 0 && use_memory(op);
}

static int bit_count(unsigned v) {
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

/* A write-only, non-earlyclobber output may share an input register.
   Prefer disjoint storage. Allocate the most constrained operand first,
   keeping the search bounded even on impossible user constraints. */
static bool assign_regs(Asm *a, unsigned read, unsigned write, unsigned *budget) {
    int best = -1, choices = 33;
    unsigned available = 0;
    for (int i = 0; i < a->count; i++) {
        Operand *op = a->ops + i;
        if (!op->mask || op->reg >= 0) continue;
        unsigned mask = op->mask;
        if (op->phase & READ) mask &= ~read;
        if (op->phase & WRITE) mask &= ~write;
        if (!mask) return false;
        int n = bit_count(mask);
        if (n < choices) {
            best = i;
            choices = n;
            available = mask;
        }
    }
    if (best < 0) return true;
    Operand *op = a->ops + best;
    unsigned used = read | write;
    for (int pass = 0; pass < 2; pass++) {
        unsigned mask = available & (pass ? used : ~used);
        for (int r = 0; mask; r++) {
            if (!(mask & BIT(r))) continue;
            mask &= ~BIT(r);
            if (!*budget) return false;
            --*budget;
            op->reg = r;
            unsigned in = op->phase & READ ? BIT(r) : 0;
            unsigned out = op->phase & WRITE ? BIT(r) : 0;
            if (assign_regs(a, read | in, write | out, budget)) return true;
            op->reg = -1;
        }
    }
    return false;
}

static bool allocate(Asm *a, int alt) {
    memset(a->ops, 0, sizeof(Operand) * a->count);
    for (int i = 0; i < a->count; i++)
        if (!constrain(a, i, alt)) return false;
    for (;;) {
        unsigned budget = 4096;
        if (assign_regs(a, a->clobbered, a->clobbered, &budget)) {
            for (int i = 0; i < a->count; i++) {
                Operand *op = a->ops + i;
                if (op->kind == TIE) op->reg = a->ops[op->tie].reg;
            }
            return true;
        }
        bool changed = false;
        for (int i = 0; i < a->count; i++) {
            Operand *op = a->ops + i;
            if (op->spill && !op->matched && use_memory(op)) {
                changed = true;
                break;
            }
        }
        if (!changed) return false;
    }
}

/* Substitute only the AT&T arm of GNU dialect alternatives. Basic asm
   strings never enter this path, so their percent signs stay literal. */
static void operand_text(Asm *a, Buf *out, int i, char mod) {
    Operand *arg = a->ops + i;
    Operand *op = arg->kind == TIE ? a->ops + arg->tie : arg;
    int size = arg->size;
    if (op->kind == FLAGS)
        error_tok(a->tok, "flag output cannot be referenced in asm text");
    if (mod == 'z' || mod == 'Z') {
        byte(out, size == 1 ? 'b' : size == 2 ? 'w' : size == 4 ? 'l' : 'q');
        return;
    }
    if (mod && strchr("BWLQ", mod)) {
        byte(out, mod + ('a' - 'A'));
        return;
    }
    if (mod == 'A') byte(out, '*');
    if (op->kind == REG) {
        int reg = op->reg;
        if (reg >= SIMD) {
            prints(out, "%%%cmm%d", mod == 't' ? 'y' : mod == 'g' ? 'z' : 'x', reg - SIMD);
            return;
        }
        if (mod == 'a') {
            prints(out, "(%%%s)", names[3][reg]);
            return;
        }
        if (mod == 'h') {
            if (reg >= 4) error_tok(a->tok, "asm high-byte operand needs a legacy register");
            prints(out, "%%%ch", "acdb"[reg]);
            return;
        }
        if (mod == 'b') size = 1;
        else if (mod == 'w') size = 2;
        else if (mod == 'k') size = 4;
        else if (mod == 'q' || mod == 'V') size = 8;
        else if (mod && !strchr("ApP", mod))
            error_tok(a->tok, "invalid asm register modifier '%%%c' for operand %d", mod, i);
        if (mod != 'V') byte(out, '%');
        prints(out, "%s", names[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3][reg]);
        return;
    }
    if (mod && !strchr("bwhkqAPpacHn", mod))
        error_tok(a->tok, "invalid asm operand modifier '%%%c'", mod);
    bool mem = op->kind == MEM;
    bool plain = mod == 'P' || mod == 'p' || mod == 'c' || mod == 'n';
    if (!mem && !plain && mod != 'a') byte(out, '$');
    int64_t v = op->c.i;
    if (mod == 'H') v = (int64_t)((uint64_t)v + 8);
    if (mod == 'n') v = (int64_t)(0 - (uint64_t)v);
    if (op->c.sym) {
        op->c.sym->referenced = true;
        op->c.sym->asm_referenced = true;
        if (mod == 'n') byte(out, '-');
        prints(out, "%s", op->c.sym->name);
        if (v) prints(out, "%+ld", (long)v);
        if (!plain && (mem || mod == 'a')) prints(out, "(%%rip)");
    } else if (mem && op->base != RIP) {
        if (v) prints(out, "%ld", (long)v);
        int base = op->base == RBP ? RBP : op->reg;
        prints(out, "(%%%s)", names[3][base]);
    } else {
        prints(out, "%ld", (long)v);
    }
}

static void expand(Asm *a, Buf *out) {
    bool choice = false, skip = false;
    const char *p = a->spec->text;
    while (*p) {
        char c = *p++;
        if (c == '{' && !choice) {
            choice = true;
            continue;
        }
        if (choice) {
            if (c == '|') { skip = true; continue; }
            if (c == '}') { choice = skip = false; continue; }
        }
        if (skip) {
            if (c == '%' && *p) p++;
            continue;
        }
        if (c != '%') {
            if (out) byte(out, c);
            continue;
        }
        if (!*p) error_tok(a->tok, "trailing '%%' in extended asm");
        if (*p == '=') {
            if (out) prints(out, "%d", a->unique);
            p++;
            continue;
        }
        if (strchr("%{|}@", *p)) {
            if (out) byte(out, *p);
            p++;
            continue;
        }
        char mod = 0;
        if ((*p | 32) >= 'a' && (*p | 32) <= 'z') mod = *p++;
        int i = number(a, &p, mod == 'l');
        if (!out) {
            if (mod == 'h') a->high[i] = true;
        } else if (mod == 'l' && a->direct_edges) {
            prints(out, "%s", a->spec->labels[i].label->sym->name);
        } else if (mod == 'l') {
            prints(out, ".Lhaya.ag.%d.%d", a->unique, i);
        } else {
            operand_text(a, out, i, mod);
        }
    }
    if (choice) error_tok(a->tok, "unterminated asm dialect alternative");
}

static void validate(Asm *a) {
    InlineAsm *s = a->spec;
    a->count = s->outputs + s->inputs;
    a->label_base = a->count;
    for (int i = 0; i < s->clobbers.len; i++) {
        const char *name = s->clobbers.data[i];
        if (special_clobber(name)) continue;
        int r = reg_number(name);
        if (r < 0) error_tok(a->tok, "unknown asm clobber '%s'", name);
        if (r == RSP || r == RBP)
            error_tok(a->tok, "asm clobber of reserved stack register '%s'", name);
        a->clobbered |= BIT(r);
    }
    int alternatives = 1;
    for (int i = 0; i < a->count; i++) {
        const char *scon = s->operands[i].constraint;
        int n = 1;
        if (strchr(scon, '+')) a->label_base++;
        for (; *scon; scon++) if (*scon == ',') n++;
        if (i && n != alternatives)
            error_tok(a->tok, "asm operands have different numbers of alternatives");
        alternatives = n;
    }
    if (a->count > 128)
        error_tok(a->tok, "too many asm operands");
    a->ops = ARRAY(Operand, a->count);
    a->high = ARRAY(bool, a->count);
    if (s->extended) expand(a, NULL);
    for (int i = 0; i < alternatives; i++)
        if (allocate(a, i)) return;
    error_tok(a->tok, "impossible operand constraints for asm '%.*s'", 80, s->text);
}

static int save_rax(CG *g) {
    int s = slot(g, 8, 8);
    store(g, RBP, -s, RAX, 8);
    return s;
}

/* Preserve the lvalue address as well as the value. In particular the
   output operand "+r"(*p++) must increment p exactly once. */
static void stage(CG *g, Operand *op) {
    if (op->fixed_sp || op->kind == IMM || (op->kind == TIE && !op->read)) return;
    Node *n = op->expr;
    if (op->kind != MEM && n->kind == N_VAR && !n->var->sym &&
        !n->var->reg && !n->var->is_vla && n->ty->kind != TY_ARRAY &&
        (op->kind != FLAGS || op->size == 1)) {
        op->value = n->var->offset;
        return;
    }
    if (op->kind != MEM && op->reg < SIMD && n->kind == N_INT)
        return;
    if (op->output || op->kind == MEM) {
        if (n->kind == N_MEMBER && n->field->bitfield)
            error_tok(n->tok, "asm requires an addressable object");
        if (op->kind == MEM && op->base != -1) return;
        gen_addr(g, n);
        op->addr = save_rax(g);
        if (op->kind == MEM) return;
    }
    if (op->size != 1 && op->size != 2 && op->size != 4 && op->size != 8)
        error_tok(n->tok, "invalid asm register operand size");
    op->value = slot(g, 8, 8);
    if (!op->read) return;
    if (op->output) {
        load(g, RAX, RAX, 0, op->size, n->ty->is_unsigned);
    } else {
        gen_expr(g, n);
        if (floating(n->ty)) {
            xmm_store(g, RBP, -op->value, 0, op->size);
            return;
        }
        if (indirect_value(n->ty))
            load(g, RAX, RAX, 0, op->size, true);
    }
    store(g, RBP, -op->value, RAX, 8);
}

static void setup(CG *g, Asm *a) {
    for (int i = 0; i < a->count; i++)
        stage(g, a->ops + i);
    for (int i = 0; i < a->count; i++) {
        Operand *op = a->ops + i;
        if (op->kind == MEM) {
            if (op->addr) load(g, op->reg, RBP, -op->addr, 8, true);
        } else if (op->read && op->value) {
            if (op->reg >= SIMD)
                xmm_load(g, op->reg - SIMD, RBP, -op->value, op->size);
            else
                load(g, op->reg, RBP, -op->value, op->size, op->expr->ty->is_unsigned);
        } else if (op->read && op->expr->kind == N_INT && op->kind != IMM) {
            imm(g, op->reg, op->expr->val);
        }
    }
}

static void writeback(CG *g, Asm *a) {
    /* Capture all registers and flags before the first address reload.
       MOV, MOVSS/SD and SETcc preserve the condition codes. */
    for (int i = 0; i < a->spec->outputs; i++) {
        Operand *op = a->ops + i;
        if (!op->value) continue;
        if (op->kind == FLAGS)
            rm(g, 0x0f90 | op->cc, false, 0, RBP, -op->value);
        else if (op->reg >= SIMD)
            xmm_store(g, RBP, -op->value, op->reg - SIMD, op->size);
        else
            store(g, RBP, -op->value, op->reg, op->size);
    }
    for (int i = 0; i < a->spec->outputs; i++) {
        Operand *op = a->ops + i;
        if (!op->addr || !op->value) continue;
        load(g, RCX, RBP, -op->addr, 8, true);
        load(g, RAX, RBP, -op->value, op->kind == FLAGS ? 1 : op->size, true);
        store(g, RCX, 0, RAX, op->size);
    }
}

void gen_asm(CG *g, Node *stmt) {
    InlineAsm *s = stmt->assembly;
    Asm a = {.tok = stmt->tok, .spec = s};
    validate(&a);
    setup(g, &a);
    a.unique = g->obj->asm_id++;
    /* A goto without register writeback can target the same local text
       symbol used by &&label. Keep branch islands for other outputs. */
    if (opt.assembly && s->nlabels) {
        a.direct_edges = true;
        for (int i = 0; i < s->outputs; i++)
            if (a.ops[i].value) a.direct_edges = false;
        for (int i = 0; a.direct_edges && i < s->nlabels; i++) {
            Label *label = s->labels[i].label;
            if (!label->sym) {
                label->sym = symbol(g->obj, format(".Lhaya.addr.%d", g->obj->symbols.len), true);
                label->asm_only = true;
            }
            label->sym->referenced = label->sym->asm_referenced = true;
        }
    }
    const char *text = s->text;
    if (s->extended) {
        Buf out = {0};
        expand(&a, &out);
        text = cstr(&out);
    }
    Jump **targets = NULL;
    Jump *islands = NULL;
    if (opt.assembly) {
        if (*text) {
            asm_fragment(g, text);
            if (track_flow() && s->nlabels) {
                targets = ARRAY(Jump *, s->nlabels + 1);
                if (a.direct_edges)
                    for (int i = 0; i < s->nlabels; i++)
                        targets[i] = label_jump(s->labels[i].label);
                push(&g->asm_targets, targets);
                flow_edge(g, g->code->len, LOCAL_ASM);
            }
        }
    } else {
        if (s->nlabels)
            islands = ARRAY(Jump, s->nlabels);
        native_asm(g, a.tok, text, a.unique, islands, s->nlabels);
    }
    writeback(g, &a);
    if (!s->nlabels || a.direct_edges) return;
    Jump done = {0};
    jmp(g, &done);
    for (int i = 0; i < s->nlabels; i++) {
        if (islands) {
            if (!islands[i].last) continue;
            bind_jump(g, &islands[i]);
        } else {
            asm_fragment(g, format(".Lhaya.ag.%d.%d:", a.unique, i));
            if (targets) {
                targets[i] = NEW(Jump);
                targets[i]->offset = g->code->len; /* placeholder start + 1 */
            }
        }
        writeback(g, &a);
        jmp(g, label_jump(s->labels[i].label));
    }
    bind_jump(g, &done);
}
