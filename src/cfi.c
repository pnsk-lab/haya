#include "cfi.h"

/* The frame layout in codegen.c has a single prologue and epilogue. Inspect
   only these two runs in the final (trimmed) instruction stream. GAS tracks
   the locations for us, even across inline asm or a shortened branch. */
typedef struct {
    size_t offset;
    const char *directive;
} CfiRow;

struct Cfi {
    Buf *out;
    CfiRow rows[40]; /* frame transitions and up to 17 pairs of saves/restores */
    size_t count, next;
};

static void check(bool ok) {
    if (!ok)
        fatal("unrecognized frame layout for unwind tables");
}

static void row(Cfi *c, size_t offset, const char *directive) {
    check(c->count < COUNT(c->rows) && (!c->count || c->rows[c->count - 1].offset < offset));
    c->rows[c->count++] = (CfiRow){offset, directive};
}

/* In a realigned frame the distance from RBP to the original stack pointer
   varies. Describe the saved register's address directly with DW_OP_breg6
   and an SLEB128 displacement in a DW_CFA_expression. */
static const char *saved(int reg, int disp, bool realign) {
    if (!realign)
        return format(".cfi_offset %d, %ld", reg, (long)disp - 16);
    Buf bytes = {0};
    int n = 1; /* DW_OP_breg6 */
    while (disp < -64) {
        prints(&bytes, ", 0x%02x", (disp & 127) | 128);
        disp >>= 7;
        n++;
    }
    prints(&bytes, ", 0x%02x", disp & 127);
    return format(".cfi_escape 0x10, %d, %d, 0x76%s", reg, n + 1, cstr(&bytes));
}

/* Nonvolatile register saves at negative offsets from RBP. In MS frames
   RSI/RDI have DWARF numbers 4/5 and XMM6..15 have numbers 23..32. */
static size_t spill(const unsigned char *p, size_t n, int *reg, int *disp, bool ms) {
    if (n < 4)
        return 0;
    size_t prefix = ms && p[0] == 0x44;
    p += prefix;
    if (n - prefix < 4)
        return 0;
    int r = (p[2] >> 3) & 7;
    if (ms && p[0] == 0x0f && p[1] == 0x11) {
        r += prefix ? 8 : 0;
        if (r < 6)
            return 0;
        r += 17;
    } else {
        if (prefix || (p[0] != 0x48 && p[0] != 0x4c) || p[1] != 0x89)
            return 0;
        r += p[0] == 0x4c ? 8 : 0;
        if (ms && (r == 6 || r == 7))
            r -= 2;
        else if (r != 3 && r < 12)
            return 0;
    }
    int rm = p[2] & 0xc7;
    if (rm != 0x45 && rm != 0x85)
        return 0;
    *reg = r;
    if (rm == 0x45) {
        *disp = (int8_t)p[3];
        return prefix + 4;
    }
    check(n - prefix >= 7);
    memcpy(disp, p + 3, 4);
    return prefix + 7;
}

Cfi *cfi_begin(Buf *out, const unsigned char *p, size_t n, Symbol *fn) {
    unsigned return_size = fn->return_size;
    Cfi *c = NEW(Cfi);
    c->out = out;
    prints(out, "\t.cfi_startproc\n");
    check(n && n >= return_size && (!return_size || (return_size == 1 && p[n - 1] == 0xc3) ||
                                    (return_size == 5 && p[n - 5] == 0xe9)));
    /* All frame offsets up to the return instruction are identical for
       a one-byte RET and a five-byte JMP to __x86_return_thunk. */
    if (return_size)
        n -= return_size - 1;
    bool realign = n >= 20 && !memcmp(p, "\x4c\x8d\x54\x24\x08\x48\x81\xe4", 8);
    size_t i;
    if (realign) {
        /* LEA sets up R10 as the CFA before aligning RSP. After the
           two pushes, the new RBP points to the caller's saved RBP. */
        check(!memcmp(p + 12, "\x41\xff\x72\xf8\x55\x48\x89\xe5", 8));
        row(c, 5, ".cfi_def_cfa %r10, 0");
        row(c, 20, saved(6, 0, true));
        i = 20;
    } else {
        if (p[0] != 0x55) /* frame-free leaf, CFA = rsp + 8 throughout */
            return c;
        check(n >= 4 && !memcmp(p + 1, "\x48\x89\xe5", 3));
        row(c, 1, ".cfi_def_cfa_offset 16\n\t.cfi_offset %rbp, -16");
        row(c, 4, ".cfi_def_cfa_register %rbp");
        i = 4;
    }
    /* No subtraction is needed for an empty or red-zone frame. */
    if (n - i >= 4 && !memcmp(p + i, "\x48\x83\xec", 3))
        i += 4;
    else if (n - i >= 7 && !memcmp(p + i, "\x48\x81\xec", 3))
        i += 7;

    size_t end = n;
    if (realign) {
        check(n - i >= 4 && !memcmp(p + i, "\x4c\x89\x55\xf8", 4));
        i += 4;
        /* DW_CFA_def_cfa_expression: *(RBP - 8). */
        row(c, i, ".cfi_escape 0x0f, 3, 0x76, 0x78, 0x06");
        if (return_size) {
            check(n - i >= 10);
            end = n - 10;
            check(!memcmp(p + end, "\x4c\x8b\x55\xf8\xc9\x49\x8d\x62\xf8", 9));
        }
    } else if (return_size) {
        check(n - i >= 2 && p[n - 2] == 0xc9); /* leave */
        end = n - 2;
    }

    /* The restore sequence mirrors the saves in the same register order.
       Check the matching loads before emitting any save rules. */
    size_t first = i;
    int last = 0;
    while (i < end) {
        int reg, disp;
        size_t len = spill(p + i, end - i, &reg, &disp, fn->ms_frame);
        if (!len || reg <= last)
            break;
        check(disp < 0 && !(disp & 7));
        i += len;
        row(c, i, saved(reg, disp, realign));
        last = reg;
    }
    if (!return_size)
        return c;
    check(end - i >= i - first);
    size_t step = end - i; /* byte distance from each save to its restore */
    while (first < i) {
        int reg, disp;
        size_t len = spill(p + first, i - first, &reg, &disp, fn->ms_frame);
        const unsigned char *q = p + first + step;
        size_t op = p[first] == 0x44 ? 2 : 1;
        check(len && !memcmp(q, p + first, op) && q[op] == (reg >= 23 ? 0x10 : 0x8b) &&
              !memcmp(q + op + 1, p + first + op + 1, len - op - 1));
        first += len;
        row(c, first + step, format(".cfi_restore %d", reg));
    }
    if (realign) {
        row(c, n - 6, ".cfi_def_cfa %r10, 0");
        row(c, n - 5, ".cfi_restore %rbp");
        row(c, n - 1, ".cfi_def_cfa %rsp, 8");
    } else {
        row(c, n - 1, ".cfi_def_cfa %rsp, 8\n\t.cfi_restore %rbp");
    }
    return c;
}

void cfi_step(Cfi *c, size_t offset) {
    if (c->next < c->count && c->rows[c->next].offset <= offset) {
        CfiRow *r = &c->rows[c->next++];
        check(r->offset == offset);
        prints(c->out, "\t%s\n", r->directive);
    }
}

void cfi_end(Cfi *c) {
    check(c->next == c->count);
    prints(c->out, "\t.cfi_endproc\n");
}
