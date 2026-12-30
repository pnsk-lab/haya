#include "i386.h"

/* Code16gcc uses 32-bit C operands and addresses. Its stack lives in one
   64 KiB segment, so BP-relative homes save an address prefix on each use. */
int i_align(void) {
    return opt.x86_bits == 16 || opt.stack4 ? 4 : opt.stack8 ? 8 : 16;
}

int i_slot(I386 *g, int size, int align) {
    if (align > i_align())
        error_tok(g->fn->var->tok, "i386 automatic alignment %d exceeds stack alignment", align);
    if (g->used < g->live) g->used = g->live;
    if (size < 0 || align < 1 || size > INT_MAX - g->used - 64)
        error_tok(g->fn->var->tok, "invalid i386 stack frame size");
    /* The call and the old EBP occupy two words below the aligned SP. */
    g->used = (int)align_up(g->used + size + 8, align) - 8;
    if (g->high < g->used) g->high = g->used;
    return -g->used;
}

const char *i_frame(int disp) {
    return format(opt.x86_bits == 16 ? "%d(%%bp)" : "%d(%%ebp)", disp);
}

static const char *asm_name(const char *name) {
    bool quote = *name == '$' || (*name >= '0' && *name <= '9');
    for (const char *s = name; *s; s++) {
        if (*s == '"' || *s == '\\' || (unsigned char)*s < ' ')
            fatal("invalid i386 symbol name");
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') ||
              (*s >= 'A' && *s <= 'Z') || *s == '.' || *s == '_' || *s == '$'))
            quote = true;
    }
    return quote ? format("\"%s\"", name) : name;
}

const char *i_symbol(Symbol *s) {
    if (s->kind == SYM_TLS)
        fatal("i386 thread-local storage is not supported");
    /* Code lives directly in file_asm. There are no text relocations for
       the deferred-definition and static-data passes to follow. */
    s->asm_referenced = s->referenced = true;
    return asm_name(s->name);
}

const char *i_new_label(I386 *g) {
    return format(".Lh.i.%d.%d", g->obj->file_asm.len, ++g->labels);
}

/* Do not dedicate a register to the GOT throughout the function. The
   saved base is stable across inline asm, nested calls and 64-bit ops. */
const char *i_got(I386 *g) {
    if (!g->thunk) {
        g->thunk = i_new_label(g);
        g->saves |= I_BX;
    }
    return i_frame(g->got);
}

void i_pic_addr(I386 *g, const char *name, bool local) {
    i_emit(g, "\tmovl %s, %%eax\n", i_got(g));
    if (local)
        i_emit(g, "\tleal %s@GOTOFF(%%eax), %%eax\n", name);
    else
        i_emit(g, "\tmovl %s@GOT(%%eax), %%eax\n", name);
}

const char *i_label(I386 *g, Label *label) {
    if (!label->aux) {
        if (label->sym)
            label->sym->sec = SEC_ABS;
        label->aux = (char *)(label->sym ? i_symbol(label->sym) : i_new_label(g));
    }
    return label->aux;
}

static void bind(I386 *g, const char *name) {
    /* A jump to the immediately following label is common after inlining,
       particularly for the last return of a function. */
    size_t n = strlen(name);
    if (g->out.len >= n + 6) {
        unsigned char *last = g->out.data + g->out.len - n - 6;
        if (!memcmp(last, "\tjmp ", 5) && !memcmp(last + 5, name, n) && last[n+5] == '\n')
            g->out.len -= n + 6;
    }
    i_emit(g, "%s:\n", name);
}

/* Narrow tests avoid loading and extending a whole word for a flag check.
   Preserve access width and frequency for volatile objects. */
static bool test_mask(I386 *g, Node *n) {
    if (n->kind != N_BITAND || n->rhs->kind != N_INT)
        return false;
    Node *a = n->lhs;
    uint64_t bits = (uint64_t)n->rhs->val;
    if (n->ty->size == 4) bits = (uint32_t)bits;
    if (!bits) return false;
    Node *v = a;
    while (v->kind == N_CAST && integer(v->lhs->ty) &&
           v->ty->size >= v->lhs->ty->size && v->ty->kind != TY_BOOL)
        v = v->lhs;
    if (v->ty->size <= 8 && !v->ty->is_volatile) {
        int off = 0;
        uint64_t mask = bits;
        while (!(mask & 255)) {
            mask >>= 8;
            off++;
        }
        int width = mask <= UINT8_MAX ? 1 : mask <= UINT16_MAX ? 2 : 4;
        if (mask <= UINT32_MAX && off + width <= v->ty->size) {
            const char *mem = i_memory(v, off);
            if (mem) {
                i_emit(g, "\ttest%c $%d, %s\n", width == 1 ? 'b' : width == 2 ? 'w' : 'l',
                       (int32_t)mask, mem);
                return true;
            }
        }
    }
    if ((uint32_t)bits && bits >> 32) return false;
    i_expr(g, a);
    if (bits <= UINT8_MAX)
        i_emit(g, "\ttestb $%d, %%al\n", (int)bits);
    else if (!(uint32_t)bits)
        i_emit(g, "\ttestl $%d, %%edx\n", (int32_t)(bits >> 32));
    else
        i_emit(g, "\ttestl $%d, %%eax\n", (int32_t)bits);
    return true;
}

static void branch(I386 *g, Node *n, const char *dest, bool yes) {
    if (n->kind == N_INT) {
        if ((n->val != 0) == yes)
            i_emit(g, "\tjmp %s\n", dest);
        return;
    }
    if (n->kind == N_NOT) {
        i_branch(g, n->lhs, dest, !yes);
        return;
    }
    if (n->kind == N_CAST && (integer(n->lhs->ty) || n->lhs->ty->kind == TY_PTR) &&
        (n->ty->kind == TY_BOOL || n->ty->size >= n->lhs->ty->size)) {
        i_branch(g, n->lhs, dest, yes);
        return;
    }
    if (n->kind == N_LAND || n->kind == N_LOR) {
        bool take = n->kind == N_LOR;
        const char *skip = yes == take ? dest : i_new_label(g);
        i_branch(g, n->lhs, skip, take);
        i_branch(g, n->rhs, dest, yes);
        if (skip != dest) bind(g, skip);
        return;
    }
    const char *cc = yes ? "ne" : "e";
    if (n->kind >= N_EQ && n->kind <= N_GE && n->lhs->ty->size <= 4 &&
        !floating(n->lhs->ty)) {
        cc = i_compare(g, n, yes);
    } else if (!test_mask(g, n)) {
        const char *mem = n->ty->size <= 4 && (integer(n->ty) || n->ty->kind == TY_PTR)
                            ? i_memory(n, 0) : NULL;
        if (mem) {
            char width = n->ty->size == 1 ? 'b' : n->ty->size == 2 ? 'w' : 'l';
            i_emit(g, "\tcmp%c $0, %s\n", width, mem);
        } else {
            i_expr(g, n);
            if (n->ty->size == 8)
                i_emit(g, "\torl %%edx, %%eax\n");
            else
                i_emit(g, "\ttestl %%eax, %%eax\n");
        }
    }
    i_emit(g, "\tj%s %s\n", cc, dest);
}

void i_branch(I386 *g, Node *n, const char *dest, bool yes) {
    int mark = g->used;
    if (++g->depth > 8192)
        error_tok(n->tok, "i386 condition too deeply nested");
    branch(g, n, dest, yes);
    g->depth--;
    g->used = mark;
}

/* Cases are sorted and disjoint. For 64-bit ranges, compare the two high
   words with the selector's signedness, then compare low words unsigned. */
static void range64(I386 *g, Case *arm, bool uns, const char *target) {
    const char *skip = i_new_label(g);
    int32_t a = (int32_t)((uint64_t)arm->lo >> 32);
    int32_t b = (int32_t)((uint64_t)arm->hi >> 32);
    i_emit(g, "\tcmpl $%d, %%edx\n", a);
    if (a == b) {
        i_emit(g, "\tjne %s\n", skip);
        if (arm->lo != arm->hi)
            i_emit(g, "\tcmpl $%d, %%eax\n\tjb %s\n", (int)arm->lo, skip);
    } else {
        const char *upper = i_new_label(g);
        i_emit(g, "\tj%s %s\n\tjne %s\n", uns ? "b" : "l", skip, upper);
        i_emit(g, "\tcmpl $%d, %%eax\n\tjb %s\n", (int)arm->lo, skip);
        bind(g, upper);
        i_emit(g, "\tcmpl $%d, %%edx\n\tj%s %s\n\tjne %s\n", b, uns ? "b" : "l", target, skip);
    }
    i_emit(g, "\tcmpl $%d, %%eax\n\tj%s %s\n", (int)arm->hi,
           arm->lo == arm->hi ? "e" : "be", target);
    bind(g, skip);
}

static void selection(I386 *g, Node *n) {
    const char *outer = g->brk;
    g->brk = i_new_label(g);
    Node *key = n->ctrl->cond, *def = n->ctrl->defcase;
    const char *miss = def ? i_label(g, def->arm->target) : g->brk;
    i_expr(g, key);
    for (Node *c = n->ctrl->cases; c; c = c->arm->next) {
        Case *arm = c->arm;
        const char *target = i_label(g, arm->target);
        if (key->ty->size == 8) {
            range64(g, arm, key->ty->is_unsigned, target);
        } else if (arm->lo == arm->hi) {
            i_emit(g, "\tcmpl $%d, %%eax\n\tje %s\n", (int)arm->lo, target);
        } else {
            i_emit(g, "\tleal %d(%%eax), %%ecx\n", (int)(0U - (uint32_t)arm->lo));
            i_emit(g, "\tcmpl $%d, %%ecx\n\tjbe %s\n", (int)(arm->hi - arm->lo), target);
        }
    }
    i_emit(g, "\tjmp %s\n", miss);
    i_stmt(g, n->body);
    bind(g, g->brk);
    g->brk = outer;
}

static void restore(I386 *g, Node *n) {
    if (n->rhs)
        i_emit(g, "\tmovl %s, %%esp\n", i_frame(-n->rhs->var->offset));
}

static void loop(I386 *g, Node *n) {
    const char *brk = g->brk, *cont = g->cont;
    const char *top = i_new_label(g), *test = i_new_label(g);
    Control *c = n->ctrl;
    if (c->init) i_stmt(g, c->init);
    if (n->kind == N_FOR && c->cond) i_emit(g, "\tjmp %s\n", test);
    bind(g, top);
    g->brk = i_new_label(g);
    g->cont = i_new_label(g);
    i_stmt(g, n->body);
    bind(g, g->cont);
    if (c->inc) i_discard(g, c->inc);
    bind(g, test);
    if (c->cond)
        i_branch(g, c->cond, top, true);
    else
        i_emit(g, "\tjmp %s\n", top);
    bind(g, g->brk);
    g->brk = brk;
    g->cont = cont;
    restore(g, n);
}

/* Fuse a single conditional exit with the branch that tests it. */
static const char *exit_target(I386 *g, Node *n) {
    while (n && n->kind == N_BLOCK && !n->rhs && n->body && !n->body->next)
        n = n->body;
    if (!n || n->rhs) return NULL;
    if (n->kind == N_GOTO) return i_label(g, n->label);
    if (n->kind == N_BREAK) return g->brk;
    if (n->kind == N_CONTINUE) return g->cont;
    if (n->kind == N_RETURN && !n->lhs) return g->done;
    return NULL;
}

void i_stmt(I386 *g, Node *n) {
    int mark = g->used, live = g->live;
    while (n->kind == N_CASE || n->kind == N_LABEL) {
        bind(g, i_label(g, n->kind == N_CASE ? n->arm->target : n->label));
        n = n->lhs;
    }
    switch (n->kind) {
    case N_NOP:
        break;
    case N_RETAIN:
        push(&g->obj->retained, n->var->sym);
        break;
    case N_BLOCK:
        for (Node *s = n->body; s; s = s->next)
            i_stmt(g, s);
        restore(g, n);
        break;
    case N_EXPR:
        i_discard(g, n->lhs);
        break;
    case N_RETURN:
        i_return(g, n->lhs);
        i_emit(g, "\tjmp %s\n", g->done);
        break;
    case N_IF: {
        const char *target = exit_target(g, n->ctrl->then);
        if (target) {
            i_branch(g, n->ctrl->cond, target, true);
            if (n->ctrl->els) i_stmt(g, n->ctrl->els);
            break;
        }
        const char *other = i_new_label(g), *end = i_new_label(g);
        i_branch(g, n->ctrl->cond, other, false);
        i_stmt(g, n->ctrl->then);
        if (n->ctrl->els) i_emit(g, "\tjmp %s\n", end);
        bind(g, other);
        if (n->ctrl->els) {
            i_stmt(g, n->ctrl->els);
            bind(g, end);
        }
        break;
    }
    case N_FOR: case N_DO:
        loop(g, n);
        break;
    case N_SWITCH:
        selection(g, n);
        break;
    case N_ASM:
        i_asm(g, n);
        break;
    case N_INDIRECT_GOTO:
        i_expr(g, n->lhs);
        i_indirect(g, false);
        break;
    case N_BREAK: case N_CONTINUE: case N_GOTO:
        restore(g, n);
        i_emit(g, "\tjmp %s\n", n->kind == N_BREAK ? g->brk :
               n->kind == N_CONTINUE ? g->cont : i_label(g, n->label));
        break;
    default:
        error_tok(n->tok, "unknown i386 statement %d", n->kind);
    }
    g->used = mark;
    g->live = live;
}

static void function_header(I386 *g, Symbol *s, const char *name) {
    const char *sec = s->section_name;
    if (sec && strchr(sec, ','))
        i_emit(g, "\t.pushsection %s\n", sec);
    else if (sec)
        i_emit(g, "\t.pushsection %s,\"ax\",@progbits\n", asm_name(sec));
    else
        i_emit(g, "\t.text\n");
    if (!s->local) i_emit(g, "\t.%s %s\n", s->weak ? "weak" : "globl", name);
    if (s->visibility == VIS_HIDDEN) i_emit(g, "\t.hidden %s\n", name);
    else if (s->visibility == VIS_INTERNAL) i_emit(g, "\t.internal %s\n", name);
    else if (s->visibility == VIS_PROTECTED) i_emit(g, "\t.protected %s\n", name);
    size_t align = opt.i386_align;
    if (align < s->alignment) align = s->alignment;
    if (align > 1) i_emit(g, "\t.balign %zu\n", align);
    i_emit(g, "\t.type %s, @function\n%s:\n", name, name);
}

static void emit_frame(I386 *g, Buf *body) {
    static const char *saved[] = { "%ebx", "%esi", "%edi" };
    int bytes = 0;
    for (int i = 0; i < 3; i++)
        if (g->saves & (1U << i)) bytes += 4;
    int frame = (int)align_up(g->high + bytes + 8, i_align()) - bytes - 8;
    if (opt.frame_limit && (unsigned)(frame + bytes) >= opt.frame_limit)
        warn_tok(g->fn->var->tok, "frame size of '%s' is %d bytes, larger than %u",
                 g->fn->var->name, frame + bytes, opt.frame_limit - 1);
    if (opt.x86_bits == 16 && frame + bytes > 65535)
        error_tok(g->fn->var->tok, "frame exceeds real-mode stack segment");
    bool omit = opt.optimize && !opt.frame_pointer && !g->needs_frame &&
                !g->dynamic && i_align() == 4 && !frame && !g->fn->has_asm &&
                !g->fn->var->ty->params && !g->sret && !g->fn->uses_va;
    if (opt.x86_bits == 16 && !omit)
        i_emit(g, "\tenterl $%d, $0\n", frame);
    else if (!omit) {
        i_emit(g, "\tpushl %%ebp\n\tmovl %%esp, %%ebp\n");
        if (frame) i_emit(g, "\tsubl $%d, %%esp\n", frame);
    }
    for (int i = 0; i < 3; i++)
        if (g->saves & (1U << i)) i_emit(g, "\tpushl %s\n", saved[i]);
    if (g->thunk) {
        /* EBX is never an incoming regparm register. The thunk returns
           the address of ADD, which is the origin of R_386_GOTPC. */
        i_emit(g, "\tcall %s\n\taddl $_GLOBAL_OFFSET_TABLE_, %%ebx\n", g->thunk);
        i_emit(g, "\tmovl %%ebx, %s\n", i_got(g));
    }
    append(&g->out, body->data, body->len);
    if (g->dynamic && bytes)
        i_emit(g, "\tleal %s, %%esp\n", i_frame(-frame - bytes));
    for (int i = 2; i >= 0; i--)
        if (g->saves & (1U << i)) i_emit(g, "\tpopl %s\n", saved[i]);
    if (!omit) i_emit(g, "\tleavel\n");
    if (g->ret_pop)
        i_emit(g, "\tret $%d\n", g->ret_pop);
    else
        i_emit(g, "\tret\n");
}

void codegen_i386(Object *obj, Function *fn) {
    I386 state = { .obj = obj, .fn = fn };
    I386 *g = &state;
    Symbol *sym = fn->var->sym;
    if (opt.function_sections && !sym->section_name)
        sym->section_name = format(".text.%s", sym->name);
    sym->sec = SEC_ABS; /* defined in file_asm, not in the x86-64 text image */
    g->done = i_new_label(g);
    if (opt.i386_pic) g->got = i_slot(g, 4, 4);
    i_params(g);
    for (Var *v = fn->locals; v; v = v->next) {
        if (v->is_param) continue;
        if (v->is_vla) {
            v->offset = -i_slot(g, 4, 4);
            continue;
        }
        if (v->ty->size < 0 || v->ty->size > INT_MAX)
            error_tok(v->tok, "invalid i386 automatic object size");
        v->offset = -i_slot(g, (int)v->ty->size, v->align);
    }
    Sibling tail = {0};
    if (opt.sibling_calls)
        find_sibling(fn, &tail);
    if (!tail.forward)
        i_stmt(g, fn->body);
    if (!opt.freestanding && !strcmp(fn->var->name, "main"))
        i_emit(g, "\txorl %%eax, %%eax\n");
    bind(g, g->done);
    if (g->sp) fatal("unbalanced i386 stack after %s", sym->name);

    Buf body = g->out;
    g->out = (Buf){0};
    const char *name = asm_name(sym->name);
    function_header(g, sym, name);
    if (tail.forward) {
        if (opt.frame_pointer)
            i_emit(g, "\tpushl %%ebp\n\tmovl %%esp, %%ebp\n\tleavel\n");
        i_emit(g, "\tjmp %s\n", i_symbol(tail.target));
    } else {
        emit_frame(g, &body);
    }
    i_emit(g, "\t.size %s, .-%s\n", name, name);
    if (g->thunk)
        i_emit(g, "%s:\n\tmovl (%%esp), %%ebx\n\tret\n", g->thunk);
    if (sym->section_name) i_emit(g, "\t.popsection\n");
    push(&obj->file_asm, cstr(&g->out));
}
