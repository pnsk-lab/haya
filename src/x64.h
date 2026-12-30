#ifndef HAYA_X64_H
#define HAYA_X64_H
#include "ast.h"

typedef struct CG CG;
typedef struct Jump Jump;
struct Jump {
    size_t offset; /* code position + 1 if bound, zero otherwise */
    size_t last;   /* last pending branch + 1, zero if none */
};
struct CG {
    Object *obj;
    Buf *code;
    Function *fn;
    int used, max_used;   /* frame bytes in use / high water mark */
    int live;             /* keep aggregate results until end of full expression */
    int stack_align;      /* required alignment of rbp + 16 */
    int incoming;         /* rbp slot for incoming CFA iff realigned, else 0 */
    int sret;             /* rbp slot for implicit return pointer, else 0 */
    int va_area;          /* rbp slot for variadic register save area */
    int va_gp, va_fp;     /* named register counts */
    int va_stack;         /* first unnamed stack arg at rbp+offset, or pointer slot if realigned */
    Sibling tail;
    Jump repeat;
    Jump ret;
    Jump *brk, *cont;
    size_t stopped;        /* one past the next code position after a transfer */
    int depth;
    bool dynamic_stack;    /* alloca, VLA or internal thunk uses the stack */
    bool need_frame;       /* return_address / frame_address builtin */
    Vec code_labels;       /* GNU labels whose address may be taken */
    Vec asm_targets;       /* NULL-terminated Jump * lists for asm goto */
    Vec lines;             /* DebugLine *, only for -g */
    Buf edges;             /* ordered native control transfers, see flow.c */
};

static inline int sysv_boundary(void) { return opt.stack8 ? 8 : 16; }

/* Emission at a new byte position or binding a possible entry point
   permits fallthrough again. This also handles transfers in GNU
   statement expressions without visiting the AST a second time. */
static inline bool stopped(CG *g) { return g->stopped == g->code->len + 1; }
/* Kernel objtool requires reachability even in translation units built
   at -O0. Keep the original branch widths in that mode. */
static inline bool track_flow(void) { return opt.optimize || opt.kernel; }
enum { LOCAL_ASM = -4, LOCAL_STOP = -3, LOCAL_CALL = -2, LOCAL_JUMP = -1 };
void stop_flow(CG *g);
void flow_edge(CG *g, size_t begin, int cc);
void compact_flow(CG *g, int first_reloc, int first_asm);

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15, RIP };
enum { CC_O, CC_NO, CC_B, CC_AE, CC_E, CC_NE, CC_BE, CC_A,
       CC_S, CC_NS, CC_P, CC_NP, CC_L, CC_GE, CC_LE, CC_G };
enum { X_ADD, X_OR, X_ADC, X_SBB, X_AND, X_SUB, X_XOR, X_CMP };
enum { X_ROL, X_ROR, X_SHL = 4, X_SHR = 5, X_SAR = 7 };

/* x64.c encoder. Operand order is destination first. Sizes in bytes.
   General ModR/M helpers generate only REX, opcode (0x0fXX allowed),
   and ModR/M, SIB, displacement. Legacy prefixes go before the call. */
void emit(CG *g, unsigned b);
void emit32(CG *g, uint32_t n);
void emit64(CG *g, uint64_t n);
void rr(CG *g, int opcode, bool w, int reg, int rm);
void rm(CG *g, int opcode, bool w, int reg, int base, int disp);
/* Load integer to RAX from base + index * (1<<scale) + disp.
   With size zero, produce the address itself. */
void indexed(CG *g, int base, int index, int scale, int disp, int size, bool uns);
void sib(CG *g, int opcode, bool w, int reg, int base, int index, int scale, int disp);
void mov(CG *g, int dst, int src); /* 64-bit */
void imm(CG *g, int dst, int64_t val);
void lea(CG *g, int dst, int base, int disp);
void load(CG *g, int dst, int base, int disp, int size, bool uns); /* normalize to 64 */
void store(CG *g, int base, int disp, int src, int size);
void alu(CG *g, int op, int dst, int src, bool w); /* X_ADD..X_CMP, w=64 else 32 */
void alui(CG *g, int op, int dst, int32_t n, bool w);
void shift(CG *g, int op, int dst, int count, bool w); /* -1 for cl */
void test_reg(CG *g, int reg, bool w);
void setcc(CG *g, int cc, int dst); /* set low byte then zero extend to 32 */
void jcc(CG *g, int cc, Jump *target);
void jmp(CG *g, Jump *target);
void bind_jump(CG *g, Jump *target);
/* A hidden weak reference can still resolve to zero. A PC-relative
   displacement cannot represent that address at every PIE or DSO base. */
static inline bool direct_symbol(const Symbol *s) {
    if (s->weak && s->sec == SEC_UNDEF) return false;
    return s->local || symbol_hidden(s);
}
void address_symbol(CG *g, int dst, Symbol *sym); /* LEA, GOTPCREL or TLS address */
void call_symbol(CG *g, Symbol *sym); /* E8 PLT32 */
void indirect_branch(CG *g, bool call); /* callback in R11, computed goto in RAX */
void function_return(CG *g); /* RET or a jump to the external return thunk */
void xmm_load(CG *g, int xmm, int base, int disp, int size); /* 4/8/16(movups) */
void xmm_store(CG *g, int base, int disp, int xmm, int size);

/* codegen.c. Evaluate to RAX (int sign/zero extended, ptr or aggregate
   address), XMM0 (float or double), ST(0) (long double). Temporaries use
   frame slots [RBP - slot], preserve g->used for internal scratch. */
int slot(CG *g, int size, int align); /* returns positive offset */
void gen_expr(CG *g, Node *expr);
Jump *label_jump(Label *label);
void asm_fragment(CG *g, const char *text);
void gen_asm(CG *g, Node *stmt);
int asm_gpr(const char *s, int *width);
int asm_condition(const char *s, size_t n);
void native_asm(CG *g, Token *tok, const char *text, int unique, Jump *labels, int nlabels);
void gen_overflow(CG *g, Node *n);

/* A 128-bit integer is represented internally by an address, like a
   complex value. The low word precedes the high word in memory. */
void wide_constant(CG *g, Node *n);
void wide_cast(CG *g, Type *from, Type *to);
void wide_unary(CG *g, NodeKind op);
void wide_binary(CG *g, NodeKind op, Type *ty, Node *rhs);
void wide_divide(CG *g, NodeKind op, Type *ty, int left, int right, int dest);
void gen_addr(CG *g, Node *expr);
void int_binary(CG *g, NodeKind op, Type *ty); /* RAX lhs, RCX rhs, clobber RDX, return normalized */
void gen_cast(CG *g, Type *from, Type *to);
void normalize(CG *g, Type *ty);  /* truncate/extend RAX to integer type */
void gen_load(CG *g, Type *ty);   /* from [RAX] */
void gen_store(CG *g, Type *ty, int base, int disp); /* scalar value to mem, consumes ST(0) */
void gen_copy(CG *g, int size); /* memcpy RDI <- RSI, clobbers RDI, RSI, RCX, RDX */

/* abi.c. RBP points at saved RBP. Stack arguments start at RBP + 16 or,
   if realigned, at R10. Memory-resident param.var slots preassigned. */
void gen_params(CG *g);
void gen_call(CG *g, Node *n);
void return_value(CG *g, Node *value); /* marshal to ABI return registers */
void gen_va(CG *g, Node *n);

/* float.c. ST(0) stack is empty before evaluating any expression. */
void fp_constant(CG *g, Node *n);
void fp_cast(CG *g, Type *from, Type *to); /* either or both floating, includes bool */
void fp_neg(CG *g, Type *ty);
void fp_binary(CG *g, NodeKind op, Type *ty, int left); /* lhs at [RBP-left], rhs in result */
void fp_builtin(CG *g, Node *n); /* includes arg evaluation */

/* cx.c. A complex result lives at [RAX], real component first.
   cx_pair evaluates both children. cx_binary starts with lhs in RAX and
   evaluates rhs exactly once. Comparisons produce a normalized integer. */
void cx_pair(CG *g, Node *n);
void cx_cast(CG *g, Type *from, Type *to);
void cx_unary(CG *g, NodeKind op, Type *ty);
void cx_binary(CG *g, NodeKind op, Type *ty, Node *rhs);

/* atomic.c. Values are integral/pointers, sizes 1,2,4,8. */
void gen_atomic(CG *g, Node *n); /* builtin, includes evaluating args */
void atomic_update(CG *g, Node *n); /* N_UPDATE on _Atomic */
#endif
