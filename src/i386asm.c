#include "i386.h"

/* i386 has only six available integer registers and four byte registers.
   Assign the incoming and outgoing halves of an asm together. Memory
   operands may need a register of their own to hold an address. */
enum { IN = 1, OUT = 2, GP = 63, BYTE_REGS = 15 };
enum { REGISTER, MEMORY, CONSTANT, FLAGS, MATCH, STACK };
static const char *const reg32[] = {"%eax", "%edx", "%ecx", "%ebx", "%esi", "%edi", "%esp", "%ebp"};
static const char *const reg16[] = {"%ax", "%dx", "%cx", "%bx", "%si", "%di", "%sp", "%bp"};
static const char *const reg8[] = {"%al", "%dl", "%cl", "%bl"};
static const char *const high8[] = {"%ah", "%dh", "%ch", "%bh"};

typedef struct {
    Node *expr;
    int kind, width, reg, tie;
    unsigned allowed, phase;
    bool read, write, matched, memory_ok;
    Constant c;
    const char *cc, *addr, *value, *upper;
} Arg;

typedef struct {
    InlineAsm *spec;
    Token *tok;
    Arg *args;
    bool *byte_reg;
    int count, label_base;
    unsigned clobbers;
    const char *unique;
    const char **targets;
} Template;

static int regno(const char *p) {
    if (*p == '%') p++;
    for (int r = 0; r < 6; r++)
        if (!strcmp(p, reg32[r]+1) || !strcmp(p, reg16[r]+1) ||
            (r < 4 && (!strcmp(p, reg8[r]+1) || !strcmp(p, high8[r]+1))))
            return r;
    return -1;
}

static int operand(Template *t, const char **ps, bool label) {
    const char *p = *ps;
    int count = label ? t->spec->nlabels : t->count;
    if (*p == '[') {
        const char *end = strchr(++p, ']');
        if (!end) error_tok(t->tok, "unterminated asm operand name");
        *ps = end+1;
        for (int i = 0; i < count; i++) {
            const char *s = label ? t->spec->labels[i].name : t->spec->operands[i].name;
            if (s && strlen(s) == (size_t)(end-p) && !memcmp(p, s, end-p)) return i;
        }
        error_tok(t->tok, "unknown asm operand '%.*s'", (int)(end-p), p);
    }
    if (*p < '0' || *p > '9') error_tok(t->tok, "expected asm operand number");
    int index = 0;
    while (*p >= '0' && *p <= '9') {
        if (index > 1000000) error_tok(t->tok, "asm operand number too large");
        index = 10 * index + (*p++ - '0');
    }
    *ps = p;
    if (label) index -= t->label_base;
    if (index < 0 || index >= count) error_tok(t->tok, "asm operand number out of range");
    return index;
}

static unsigned registers(char c) {
    const char *fixed = "adcbSD";
    const char *p = strchr(fixed, c);
    if (p) return 1u << (p - fixed);
    if (strchr("rRpgX", c)) return GP;
    if (c == 'q' || c == 'Q') return BYTE_REGS;
    if (c == 'U') return 7;
    if (c == 'A') return 3;
    return 0;
}

static bool accepts(char c, Constant v) {
    if (v.sym) return !opt.i386_pic && v.sym->kind != SYM_TLS && strchr("iesgpX", c);
    int64_t x = v.i;
    switch (c) {
    case 'i': case 'n': case 'p': case 'g': case 'X': return true;
    case 'e': return x == (int32_t)x;
    case 'Z': return x == (uint32_t)x;
    case 'I': return x >= 0 && x < 32;
    case 'J': return x >= 0 && x < 64;
    case 'K': return x == (int8_t)x;
    case 'L': return x == 255 || x == 65535 || x == UINT32_MAX;
    case 'M': return x >= 0 && x < 4;
    case 'N': return x >= 0 && x < 256;
    case 'O': return x >= 0 && x < 128;
    default: return false;
    }
}

static bool valid_cc(const char *cc) {
    static const char *const names[] = {
        "o","no","b","c","nae","ae","nb","nc","e","z","ne","nz","be","na","a","nbe",
        "s","ns","p","pe","np","po","l","nge","ge","nl","le","ng","g","nle"
    };
    for (int i = 0; i < (int)COUNT(names); i++)
        if (!strcmp(cc, names[i])) return true;
    return false;
}

static void use_memory(Arg *a) {
    a->kind = MEMORY;
    a->phase = IN;
    a->value = i_memory(a->expr, 0);
    a->allowed = a->value ? 0 : GP;
}

static bool constraint(Template *t, int i, int alt) {
    Arg *a = &t->args[i];
    AsmOperand *arg = &t->spec->operands[i];
    Node *n = a->expr = arg->expr;
    Type *ty = n->ty;
    a->write = i < t->spec->outputs;
    a->read = !a->write || strchr(arg->constraint, '+');
    a->width = ty->kind == TY_ARRAY || ty->kind == TY_FUNC ? 4 : (int)ty->size;
    a->phase = (a->read ? IN : 0) | (a->write ? OUT : 0);
    a->reg = -1;
    bool scalar_arg = integer(ty) || ty->kind == TY_PTR || ty->kind == TY_ARRAY ||
                      ty->kind == TY_FUNC;
    bool constant = !a->write && scalar_arg && evaluate(n, &a->c);
    int fixed = -1;
    if (n->kind == N_VAR && n->var->asm_register) {
        fixed = n->var->reg == 4 || n->var->reg == 5
                    ? n->var->reg + 2 : regno(n->var->asm_register);
        if (fixed < 0) error_tok(n->tok, "unknown i386 register '%s'", n->var->asm_register);
    }
    const char *p = arg->constraint;
    for (int j = 0; j < alt; j++) p = strchr(p, ',') + 1;
    const char *end = strchr(p, ',');
    if (!end) end = p + strlen(p);
    while (p < end) {
        char c = *p++;
        if (c == '#') break;
        if (strchr("=+%?!*^$ \t", c)) continue;
        if (c == '&') {
            a->phase |= IN;
        } else if (c == '@' && end-p > 2 && !memcmp(p, "cc", 2)) {
            a->kind = FLAGS;
            a->cc = copystr(p + 2, end - p - 2);
            return a->write && !a->read && integer(ty) && valid_cc(a->cc);
        } else if (c == '[' || (c >= '0' && c <= '9')) {
            p--;
            a->tie = operand(t, &p, false);
            if (a->write || a->tie >= t->spec->outputs || p != end || !scalar_arg) return false;
            Arg *o = &t->args[a->tie];
            if (o->kind != REGISTER || o->read || o->matched ||
                (o->width == 8) != (a->width == 8)) return false;
            o->phase |= IN;
            o->matched = true;
            if (a->width == 1 || t->byte_reg[i]) o->allowed &= BYTE_REGS;
            if (fixed >= 0) o->allowed &= 1u << fixed;
            a->kind = MATCH;
            a->allowed = 0;
            return o->allowed != 0;
        } else {
            if (!registers(c) && !strchr("moVinesIJKLMNOZ", c)) return false;
            if (constant && fixed < 0 && accepts(c, a->c)) {
                a->kind = CONSTANT;
                a->allowed = 0;
                return true;
            }
            a->allowed |= registers(c);
            if (strchr("moVgX", c) && fixed < 0 && lvalue(n) &&
                !(n->kind == N_MEMBER && n->field->bitfield)) a->memory_ok = true;
        }
    }
    if (!scalar_arg || (a->write && ty->kind == TY_ARRAY)) a->allowed = 0;
    if (a->width == 8) a->allowed = (a->allowed & 3) == 3 ? 1 : 0;
    if (a->width == 1 || t->byte_reg[i]) a->allowed &= BYTE_REGS;
    if (fixed >= 6) {
        if (a->allowed != GP || a->width != 4) return false;
        a->kind = STACK;
        a->reg = fixed;
        a->allowed = 0;
        return true;
    }
    if (fixed >= 0) a->allowed &= 1u << fixed;
    if (fixed >= 0 && !a->write && !ty->is_volatile && !ty->is_atomic) {
        /* Listing a read-write fixed variable again as an input does
           not require a second copy of the incoming register. */
        for (int j = 0; j < i; j++) {
            Arg *b = &t->args[j];
            if (b->kind == REGISTER && b->read && a->allowed == b->allowed &&
                b->expr->kind == N_VAR && b->expr->var == n->var) {
                a->kind = MATCH;
                a->tie = j;
                a->read = false;
                a->allowed = 0;
                return true;
            }
        }
    }
    if (!a->allowed) {
        if (!a->memory_ok) return false;
        use_memory(a);
    }
    return true;
}

/* At most six distinct assignments in either phase. Try free registers
   first, then reuse inputs for non-earlyclobber write-only outputs. */
static bool choose(Template *t, unsigned in, unsigned out, int *budget) {
    Arg *best = NULL;
    unsigned mask = 0;
    int choices = 7;
    for (int i = 0; i < t->count; i++) {
        Arg *a = &t->args[i];
        if (!a->allowed || a->reg >= 0) continue;
        unsigned used = (a->phase & IN ? in : 0) | (a->phase & OUT ? out : 0);
        unsigned avail = a->allowed & ~used;
        if (a->kind == REGISTER && a->width == 8 && (used & 3)) return false;
        if (!avail) return false;
        int n = 0;
        for (unsigned bits = avail; bits; bits &= bits-1) n++;
        if (n < choices) {
            best = a;
            choices = n;
            mask = avail;
        }
    }
    if (!best) return true;
    for (int pass = 0; pass < 2; pass++) {
        unsigned avail = mask & (pass ? in|out : ~(in|out));
        for (int r = 0; r < 6; r++) {
            unsigned take = 1u << r;
            if (!(avail & take)) continue;
            if (--*budget < 0) return false;
            if (best->kind == REGISTER && best->width == 8) take = 3;
            best->reg = r;
            if (choose(t, best->phase & IN ? in|take : in,
                       best->phase & OUT ? out|take : out, budget)) return true;
            best->reg = -1;
        }
    }
    return false;
}

static bool allocate(Template *t, int alt) {
    memset(t->args, 0, sizeof(Arg) * t->count);
    for (int i = 0; i < t->count; i++)
        if (!constraint(t, i, alt)) return false;
    /* For a single rm operand no other memory operand or matching
       constraint can compete. Use the existing frame slot directly. */
    if (opt.optimize && t->count == 1) {
        Arg *a = t->args;
        if (a->kind == REGISTER && a->memory_ok && !t->byte_reg[0] && i_memory(a->expr, 0))
            use_memory(a);
    }
    int budget = 4096;
    while (!choose(t, t->clobbers, t->clobbers, &budget)) {
        int i = 0;
        for (; i < t->count; i++) {
            Arg *a = &t->args[i];
            if (a->kind == REGISTER && a->memory_ok && !a->matched) {
                use_memory(a);
                break;
            }
        }
        if (i == t->count) return false;
    }
    for (int i = 0; i < t->count; i++)
        if (t->args[i].kind == MATCH) t->args[i].reg = t->args[t->args[i].tie].reg;
    return true;
}

static const char *regname(int r, int size) {
    if (size == 1) return reg8[r];
    return size == 2 ? reg16[r] : reg32[r];
}

static char suffix(int width) {
    return width == 1 ? 'b' : width == 2 ? 'w' : width == 8 ? 'q' : 'l';
}

static void render(Buf *out, Arg *a, char mod) {
    int width = a->width;
    if (mod == 'z' || mod == 'Z') {
        byte(out, suffix(width));
        return;
    }
    if (mod && strchr("BWLQ", mod)) {
        byte(out, mod + 'a' - 'A');
        return;
    }
    if (mod == 'A') byte(out, '*');
    if (a->kind == FLAGS)
        error_tok(a->expr->tok, "flag output cannot appear in asm template");
    if (a->kind == CONSTANT) {
        int64_t x = a->c.i;
        if (mod && !strchr("bhwkqPcnaAp", mod))
            error_tok(a->expr->tok, "invalid asm immediate modifier '%%%c'", mod);
        if (!mod || !strchr("Pcnap", mod)) byte(out, '$');
        if (mod == 'n') x = (int64_t)(0 - (uint64_t)x);
        if (a->c.sym) {
            if (mod == 'n') byte(out, '-');
            prints(out, "%s", i_symbol(a->c.sym));
            if (x) prints(out, "%+ld", (long)x);
        } else prints(out, "%ld", (long)x);
    } else if (a->kind == MEMORY) {
        if (mod && !strchr("bhwkqPHaAp", mod))
            error_tok(a->expr->tok, "invalid asm memory modifier '%%%c'", mod);
        if (a->reg >= 0) {
            if (mod == 'H') byte(out, '8');
            prints(out, "(%s)", reg32[a->reg]);
        } else {
            const char *mem = mod == 'H' ? i_memory(a->expr, 8) : a->value;
            if (!mem) error_tok(a->expr->tok, "asm memory offset out of range");
            prints(out, "%s", mem);
        }
    } else if (mod == 'a') prints(out, "(%s)", reg32[a->reg]);
    else if (mod == 'h') prints(out, "%s", high8[a->reg]);
    else {
        if (mod == 'b') width = 1;
        else if (mod == 'w') width = 2;
        else if (mod == 'k' || mod == 'q' || mod == 'V') width = 4;
        else if (mod && !strchr("APp", mod))
            error_tok(a->expr->tok, "invalid asm register modifier '%%%c'", mod);
        prints(out, "%s", regname(a->reg, width) + (mod == 'V'));
    }
}

/* The first pass collects implicit byte-register constraints from the
   template. Select only the AT&T half of {att|intel} alternatives. */
static void expand(Template *t, Buf *out) {
    bool choice = false, skip = false;
    const char *p = t->spec->text;
    while (*p) {
        char ch = *p++;
        if (!choice && ch == '{') { choice = true; continue; }
        if (choice && ch == '|') { skip = true; continue; }
        if (choice && ch == '}') { choice = skip = false; continue; }
        if (skip) {
            if (ch == '%' && *p) p++;
        } else if (ch != '%') {
            if (out) byte(out, ch);
        } else if (!*p) {
            error_tok(t->tok, "trailing '%%' in asm template");
        } else if (*p == '=') {
            p++;
            if (out) prints(out, "%s", t->unique);
        } else if (strchr("%{}|@", *p)) {
            if (out) byte(out, *p);
            p++;
        } else {
            char mod = (*p | 32) >= 'a' && (*p | 32) <= 'z' ? *p++ : 0;
            int i = operand(t, &p, mod == 'l');
            if (!out) {
                if (mod == 'h' || mod == 'b') t->byte_reg[i] = true;
            } else if (mod == 'l') prints(out, "%s", t->targets[i]);
            else render(out, &t->args[i], mod);
        }
    }
    if (choice) error_tok(t->tok, "unterminated asm alternative");
}

static void plan(I386 *g, Template *t) {
    InlineAsm *s = t->spec;
    t->label_base = t->count = s->inputs + s->outputs;
    if (t->count > 128) error_tok(t->tok, "too many asm operands");
    int alternatives = 1;
    for (int i = 0; i < t->count; i++) {
        int count = 1;
        const char *p = s->operands[i].constraint;
        if (strchr(p, '+')) t->label_base++;
        for (; *p; p++) if (*p == ',') count++;
        if (i && count != alternatives)
            error_tok(t->tok, "asm operands have different numbers of alternatives");
        alternatives = count;
    }
    for (int i = 0; i < s->clobbers.len; i++) {
        const char *p = s->clobbers.data[i];
        if (!strcmp(p,"cc") || !strcmp(p,"memory") || !strcmp(p,"flags") ||
            !strcmp(p,"dirflag") || !strcmp(p,"fpsr")) continue;
        int r = regno(p);
        if (r < 0) error_tok(t->tok, "unknown or reserved i386 asm clobber '%s'", p);
        t->clobbers |= 1u << r;
    }
    t->args = ARRAY(Arg, t->count);
    t->byte_reg = ARRAY(bool, t->count);
    expand(t, NULL);
    for (int i = 0; i < alternatives; i++) {
        if (!allocate(t, i)) continue;
        unsigned used = t->clobbers;
        for (int j = 0; j < t->count; j++) {
            int r = t->args[j].reg;
            if (r >= 0) used |= 1u << r;
        }
        if (used & 8) g->saves |= I_BX;
        if (used & 16) g->saves |= I_SI;
        if (used & 32) g->saves |= I_DI;
        return;
    }
    error_tok(t->tok, "impossible operand constraints for asm '%.*s'", 80, s->text);
}

static const char *save(I386 *g) {
    const char *dst = i_frame(i_slot(g, 4, 4));
    i_emit(g, "\tmovl %%eax, %s\n", dst);
    return dst;
}

/* Evaluate each nontrivial input and each output address exactly once.
   Keep results out of the register bank until evaluation has finished. */
static void stage(I386 *g, Arg *a) {
    Node *n = a->expr;
    if (a->kind == CONSTANT || a->kind == STACK || (a->kind == MATCH && !a->read)) return;
    if (a->kind == MEMORY) {
        if (a->value) return;
        if (n->kind == N_DEREF) {
            Node *p = n->lhs;
            while (p->kind == N_CAST && p->lhs->ty->size == 4 &&
                   (integer(p->lhs->ty) || p->lhs->ty->kind == TY_PTR)) p = p->lhs;
            if (p->ty->size == 4 && (a->value = i_memory(p, 0))) return;
        }
        i_addr(g, n);
        a->value = save(g);
        return;
    }
    if (a->width != 1 && a->width != 2 && a->width != 4 && a->width != 8)
        error_tok(n->tok, "invalid i386 asm register operand size");
    if (n->kind == N_INT) return;
    if (n->ty->kind != TY_ARRAY && n->ty->kind != TY_FUNC) {
        a->value = i_memory(n, 0);
        if (a->value && a->width == 8) a->upper = i_memory(n, 4);
        if (a->value && (a->width != 8 || a->upper)) return;
    }
    if (a->write) {
        if (n->kind == N_MEMBER && n->field->bitfield)
            error_tok(n->tok, "asm requires an addressable output");
        /* An unaliased local pointer is already a saved address. */
        if (!a->read && n->kind == N_DEREF && n->lhs->kind == N_VAR) {
            Var *v = n->lhs->var;
            if (!v->sym && !v->address_taken && !v->ty->is_volatile)
                a->addr = i_memory(n->lhs, 0);
        }
        if (!a->addr) {
            i_addr(g, n);
            a->addr = save(g);
            if (a->read) i_load(g, n->ty, "(%eax)");
        }
        if (!a->read && a->kind == REGISTER && a->reg != 2) return;
    } else i_expr(g, n);
    int off = i_slot(g, a->width, a->width > 4 ? 4 : a->width);
    a->value = i_frame(off);
    if (a->width == 8) a->upper = i_frame(off + 4);
    if (a->read) {
        if (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC)
            i_emit(g, "\tmovl %%eax, %s\n", a->value);
        else i_store(g, n->ty, a->value);
    }
}

static void setup(I386 *g, Arg *a) {
    if (a->reg < 0 || a->kind == STACK) return;
    if (a->kind == MEMORY) {
        i_emit(g, "\tmovl %s, %s\n", a->value, reg32[a->reg]);
    } else if (a->read) {
        int width = a->width == 8 ? 4 : a->width;
        const char *reg = regname(a->reg, width);
        if (a->expr->kind == N_INT) {
            int32_t k = (int32_t)a->expr->val;
            if (width == 1) k = (int8_t)k;
            if (width == 2) k = (int16_t)k;
            i_emit(g, "\tmov%c $%d, %s\n", suffix(width), k, reg);
            if (a->width == 8)
                i_emit(g, "\tmovl $%d, %%edx\n", (int32_t)((uint64_t)a->expr->val >> 32));
        } else {
            i_emit(g, "\tmov%c %s, %s\n", suffix(width), a->value, reg);
            if (a->width == 8) i_emit(g, "\tmovl %s, %%edx\n", a->upper);
        }
    }
}

/* Capture ECX first so it can hold each output pointer in turn. Leave
   EAX available for flag extension. MOV, SETcc and MOVZX preserve flags. */
static void writeback(I386 *g, Template *t) {
    for (int i = 0; i < t->spec->outputs; i++) {
        Arg *a = &t->args[i];
        if (a->kind == REGISTER && a->reg == 2)
            i_emit(g, "\tmov%c %s, %s\n", suffix(a->width), regname(2, a->width), a->value);
    }
    for (int i = 0; i < t->spec->outputs; i++) {
        Arg *a = &t->args[i];
        if (a->kind != REGISTER || a->reg == 2) continue;
        int w = a->width == 8 ? 4 : a->width;
        if (a->addr) i_emit(g, "\tmovl %s, %%ecx\n", a->addr);
        i_emit(g, "\tmov%c %s, %s\n", suffix(w), regname(a->reg, w), a->addr ? "(%ecx)" : a->value);
        if (a->width == 8) i_emit(g, "\tmovl %%edx, %s\n", a->addr ? "4(%ecx)" : a->upper);
    }
    for (int i = 0; i < t->spec->outputs; i++) {
        Arg *a = &t->args[i];
        if (a->kind == FLAGS) {
            if (a->width == 1) i_emit(g, "\tset%s %s\n", a->cc, a->value);
            else {
                i_emit(g, "\tset%s %%al\n\tmovzbl %%al, %%eax\n", a->cc);
                if (a->width == 8) i_emit(g, "\tmovl $0, %%edx\n");
                i_store(g, a->expr->ty, a->value);
            }
        }
        if (a->addr && (a->kind == FLAGS || a->reg == 2)) {
            i_emit(g, "\tmovl %s, %%ecx\n", a->addr);
            i_load(g, a->expr->ty, a->value);
            i_store(g, a->expr->ty, "(%ecx)");
        }
    }
}

void i_asm(I386 *g, Node *n) {
    InlineAsm *s = n->assembly;
    if (!s->extended) {
        i_emit(g, "\t%s\n", s->text);
        return;
    }
    Template t = {.tok = n->tok, .spec = s};
    plan(g, &t);
    int mark = g->used;
    for (int i = 0; i < t.count; i++) stage(g, &t.args[i]);
    for (int i = 0; i < t.count; i++) setup(g, &t.args[i]);
    bool bridge = false;
    for (int i = 0; i < s->outputs; i++) bridge |= t.args[i].kind != MEMORY;
    t.targets = ARRAY(const char *, s->nlabels);
    for (int i = 0; i < s->nlabels; i++)
        t.targets[i] = bridge ? i_new_label(g) : i_label(g, s->labels[i].label);
    if (strstr(s->text, "%=")) t.unique = format("%d%08d", g->obj->file_asm.len + 1, ++g->labels);
    byte(&g->out, '\t');
    expand(&t, &g->out);
    byte(&g->out, '\n');
    writeback(g, &t);
    if (bridge && s->nlabels) {
        const char *done = i_new_label(g);
        i_emit(g, "\tjmp %s\n", done);
        for (int i = 0; i < s->nlabels; i++) {
            i_emit(g, "%s:\n", t.targets[i]);
            writeback(g, &t);
            i_emit(g, "\tjmp %s\n", i_label(g, s->labels[i].label));
        }
        i_emit(g, "%s:\n", done);
    }
    g->used = mark;
}
